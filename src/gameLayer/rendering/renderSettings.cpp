#include <rendering/renderSettings.h>
#include <rendering/crt.h>
#include <gamePlayLogic.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <platform/platformInput.h>
#include "multyPlayer/createConnection.h"
#include <audioEngine.h>
#include <safeSave.h>
#include <sstream>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <cctype>

void displayRenderSettingsMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Rendering", Colors_Gray, programData.ui.buttonTexture);

	displayRenderSettingsMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}

#define DEFAULT_SLIDER Colors_White, programData.ui.buttonTexture, Colors_Gray, programData.ui.buttonTexture, Colors_White
#define DEFAULT_SLIDER_TRANSPARENT {1,1,1,0.65}, programData.ui.buttonTexture, {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65}, programData.ui.buttonTexture, {1,1,1,0.65}
#define DEFAULT_COLOR_PICKER programData.ui.buttonTexture, programData.ui.buttonTexture, Colors_Gray, Colors_Gray
#define DEFAULT_COLOR_PICKER_TRANSPARENT programData.ui.buttonTexture, programData.ui.buttonTexture, {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65}, {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65}

void displayRenderSettingsMenu(ProgramData &programData)
{

	for (auto &s : programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId])
	{
		if (s == "Rendering" || s == "Settings")
		{
			programData.ui.renderer2d.renderText({150,50},
				("fps: " + std::to_string(programData.currentFps)).c_str(), programData.ui.font, Colors_Gray, 0.75f);
			break;
		}
	}



	programData.ui.menuRenderer.Text("Rendering Settings...", Colors_White);

	programData.ui.menuRenderer.sliderInt("View Distance", &getShadingSettings().viewDistance,
		1, 50, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);

	programData.ui.menuRenderer.sliderInt("Lod Strength", &getShadingSettings().lodStrength,
		0, 5, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);

#pragma region water
{
	programData.ui.menuRenderer.BeginMenu("Water", Colors_Gray, programData.ui.buttonTexture);

	programData.ui.menuRenderer.Text("Water settings...", Colors_White);


	programData.ui.menuRenderer.colorPicker("Water color",
		&programData.renderer.shadingSettings.waterColor[0],
		programData.ui.buttonTexture, programData.ui.buttonTexture, Colors_Gray, Colors_Gray);
	getShadingSettings().waterColor = programData.renderer.shadingSettings.waterColor;


	programData.ui.menuRenderer.colorPicker("Under water color",
		&programData.renderer.shadingSettings.underWaterColor[0],
		programData.ui.buttonTexture, programData.ui.buttonTexture, Colors_Gray, Colors_Gray);
	getShadingSettings().underWaterColor = programData.renderer.shadingSettings.underWaterColor;


	programData.ui.menuRenderer.sliderFloat("Underwater Fog strength",
		&programData.renderer.shadingSettings.underwaterDarkenStrength,
		0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray, 
		programData.ui.buttonTexture, Colors_White
		);
	getShadingSettings().underwaterDarkenStrength = programData.renderer.shadingSettings.underwaterDarkenStrength;


	programData.ui.menuRenderer.sliderFloat("Underwater Fog Distance",
		&programData.renderer.shadingSettings.underwaterDarkenDistance,
		0, 40, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);
	getShadingSettings().underwaterDarkenDistance = programData.renderer.shadingSettings.underwaterDarkenDistance;


	programData.ui.menuRenderer.sliderFloat("Underwater Fog Gradient",
		&programData.renderer.shadingSettings.fogGradientUnderWater,
		0, 32, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);
	getShadingSettings().fogGradientUnderWater = programData.renderer.shadingSettings.fogGradientUnderWater;


	static glm::vec4 colors[] = {{0.6,0.9,0.6,1}, Colors_Red};

	programData.ui.menuRenderer.toggleOptions("Water type: ", "cheap|fancy",
		&getShadingSettings().waterType, true, Colors_White, colors, programData.ui.buttonTexture,
		Colors_Gray,
		"How the water should be rendered\n-Cheap: \
good performance.\n-Fancy: significant performance cost but looks very nice.");

	programData.ui.menuRenderer.EndMenu();
}
#pragma endregion

#pragma region bloom
	programData.ui.menuRenderer.BeginMenu("Bloom", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("Bloom settings...", Colors_White);

	programData.ui.menuRenderer.toggleOptions("BLoom: ", "OFF|ON", &getShadingSettings().bloom, true, Colors_White, 0, programData.ui.buttonTexture,
		Colors_Gray);

	if (getShadingSettings().bloom)
	{
		programData.ui.menuRenderer.sliderFloat("Bloom Multiplier", &getShadingSettings().bloomMultiplier, 0, 1, DEFAULT_SLIDER);
		programData.ui.menuRenderer.sliderFloat("Bloom Tresshold", &getShadingSettings().bloomTresshold, 0.1, 1, DEFAULT_SLIDER);
		programData.ui.menuRenderer.toggleOptions("Sky glow on world: ", "OFF|ON", &getShadingSettings().skyGlowOnWorld, true,
			Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
			"Off: the sky's blue haze stays off the trees and hills in front of it, so their colors stay clear. On: as before.");
	};

	programData.ui.menuRenderer.EndMenu();
#pragma endregion

#pragma region crt
	programData.ui.menuRenderer.BeginMenu("CRT effect", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("CRT effect settings...", Colors_White);

	programData.ui.menuRenderer.toggleOptions("CRT: ", "OFF|ON", &getShadingSettings().crt, true, Colors_White, 0, programData.ui.buttonTexture,
		Colors_Gray);

	if (getShadingSettings().crt)
	{
		programData.ui.menuRenderer.sliderInt("Intensity", &getShadingSettings().crtIntensity, 1, 100, DEFAULT_SLIDER);
	};

	programData.ui.menuRenderer.EndMenu();
#pragma endregion

#pragma region screen effects
	programData.ui.menuRenderer.BeginMenu("Screen effects", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("Flashes and tints from damage, low health, poison and water...", Colors_White);

	programData.ui.menuRenderer.toggleOptions("Screen effects: ", "OFF|ON", &getShadingSettings().screenEffects, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray);

	programData.ui.menuRenderer.Text("The PlayStation look: wobbling vertices, warping textures, 15-bit color...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("PSX look: ", "OFF|IN SNOW|ALWAYS", &getShadingSettings().psxLook, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray);
	programData.ui.menuRenderer.toggleOptions("PSX pixels: ", "ONE SAMPLE|AVERAGED", &getShadingSettings().psxAverage, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Averaged: each big pixel is the average of the screen under it, so far grass and flowers stop shimmering. One sample: sharper, and it shimmers.");

	programData.ui.menuRenderer.EndMenu();
#pragma endregion

#pragma region grass
	// The grass's settings together (roadmap F3, F4): the look, how much of it
	// is kept far out, how far it is tall, and its shadows.
	programData.ui.menuRenderer.BeginMenu("Grass", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("Grass: real blades near you, swaying in the wind, or the flat look...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass: ", "FLAT|BLADES", &getShadingSettings().grassBlades, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray);

	programData.ui.menuRenderer.Text("Grass style: the near grass as mesh clumps, curved blades or cards...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass style: ", "MESH CLUMPS|CURVED BLADES|CARDS",
		&getShadingSettings().grassStyle, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Curved blades are the newest and the fastest; cards the slowest.");

	programData.ui.menuRenderer.Text("Grass detail: how much of each tuft is kept farther from you...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass detail: ", "LOW|MEDIUM|HIGH|ULTRA",
		&getShadingSettings().grassDetail, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray);

	programData.ui.menuRenderer.Text("Grass reach: how far from you the grass is tall, in blocks...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass reach: ", "24|32|40|48",
		&getShadingSettings().grassReach, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Past it the grass is the far, flat look. A shorter reach is faster.");

	if (getShadingSettings().shadows)
	{
		// Best left off (2026-11-23): on, the swaying grass casts into the
		// shadow maps and the far grass flickers (docs/roadmap.md, the
		// shadow notes under M8). The warning shows while it is on.
		programData.ui.menuRenderer.Text("Grass shadows: the grass shading the ground and itself...", Colors_White);
		if (getShadingSettings().grassShadows)
		{
			programData.ui.menuRenderer.Text("Warning: on, the far grass flickers as it sways. Best left off.",
				glm::vec4(1.f, 0.7f, 0.25f, 1.f));
		}
		programData.ui.menuRenderer.toggleOptions("Grass shadows: ", "OFF|ON",
			&getShadingSettings().grassShadows, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
			"Leave off: on, the swaying grass makes the far grass flicker. Off is also faster. Only with shadows on.");
	}

	programData.ui.menuRenderer.Text("Grass sway: the wind moving the grass and leaves, or both standing still...", Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass sway: ", "OFF|ON",
		&getShadingSettings().grassSway, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Off stands the grass and leaves still.");

	programData.ui.menuRenderer.Text("Grass flowers: daisies, buttercups, bellflowers and seed heads in the grass...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass flowers: ", "OFF|ON",
		&getShadingSettings().grassFlowers, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Off leaves only the grass.");

	programData.ui.menuRenderer.Text("Grass far cards: the grass far away, pictured from the curved blades...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass far cards: ", "OLD|FROM THE BLADES",
		&getShadingSettings().grassFarCards, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Old: the tall-grass sprite, recoloured. Only with curved blades.");

	programData.ui.menuRenderer.Text("Grass sun glow: the sun through the blades, and their sheen...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass sun glow: ", "OFF|ON",
		&getShadingSettings().grassSunGlow, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Facing the sun, the thin blade tips glow. Only with curved blades.");

	programData.ui.menuRenderer.Text("Grass bands: curved blades up close, cards pictured from them beyond...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass bands: ", "ALL BLADES|BLADES NEAR",
		&getShadingSettings().grassBands, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Blades near is faster. All blades: the tall grass is blades out to near the reach's end. Only with curved blades.");

	programData.ui.menuRenderer.Text("Grass blade count: as many blades far off as near, or fewer...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass blade count: ", "THIN FAR|STEADY",
		&getShadingSettings().grassSteadyBlades, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Steady: no grass grows in as you walk up to it. Thin far is faster, but blades grow in front of you. Only with curved blades.");

	programData.ui.menuRenderer.Text("Grass painted far: the grass carried on to the horizon, painted on the ground...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass painted far: ", "OFF|ON",
		&getShadingSettings().grassFarPaint, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Off: past the blades the grass blocks show their plain tops, and from up high the grass ends in a ring. Only with curved blades.");

	programData.ui.menuRenderer.Text("Grass turf: the grass carried on to the horizon as tall as the blades...",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Grass turf: ", "OFF|ON",
		&getShadingSettings().grassTurf, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Comes in as the blades and far cards go, in the painted grass's place. Off: painted or bare ground past them. Only with curved blades.");
	programData.ui.menuRenderer.toggleOptions("Far turf: ", "FULL|LIGHT",
		&getShadingSettings().grassTurfThin, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"Light: the turf far off drawn with fewer layers (two past 48 blocks, one past 96). Much faster from up high.");
	programData.ui.menuRenderer.toggleOptions("Far turf walk: ", "6|3|2",
		&getShadingSettings().grassFarTurfWalk, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"The most strands each far turf layer (past 48 blocks) looks at. Fewer is faster from up high, the turf a little thinner. 6 is the old look.");
	programData.ui.menuRenderer.toggleOptions("Far card pictures: ", "OLD|THICK",
		&getShadingSettings().grassFarCardThick, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"The far grass cards' pictures. Thick: twice the blades in each clump, so the far grass is as full as the near blades. Old is the old look.");
	programData.ui.menuRenderer.toggleOptions("Far card colour: ", "OLD|MATCHED",
		&getShadingSettings().grassFarCardColour, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"The far grass cards' colour. Matched: the colour of the near blades at the same distance, for green, dry and snowy grass. Old is the old look.");
	programData.ui.menuRenderer.toggleOptions("Grass ground from above: ", "DARK|FADED",
		&getShadingSettings().grassGroundFade, true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"The ground under the blades is darkened. Faded: less so the higher you are above it, so from up high the blades are no dark circle round you. Dark is the old look.");

	programData.ui.menuRenderer.EndMenu();
#pragma endregion

#pragma region lights
	programData.ui.menuRenderer.BeginMenu("Lights", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("Lights settings...", Colors_White);

	programData.ui.menuRenderer.toggleOptions("Lights: ", "OFF|ON", &getShadingSettings().useLights, true, Colors_White, 0,
		programData.ui.buttonTexture, Colors_Gray, "If this is on, torches will contribute with specualr and diffuse lights.");

	if (getShadingSettings().useLights)
	{
		programData.ui.menuRenderer.sliderInt("Max lights", &getShadingSettings().maxLights, 1, 100, DEFAULT_SLIDER);
		programData.ui.menuRenderer.sliderFloat("Lights strength", &getShadingSettings().lightsStrength, 0.1, 2, DEFAULT_SLIDER);
	};

	programData.ui.menuRenderer.EndMenu();
#pragma endregion

#pragma region color post processing
	programData.ui.menuRenderer.BeginMenu("Color post processing", Colors_Gray, programData.ui.buttonTexture);

	programData.ui.menuRenderer.Text("Color post processing", {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65});

	//static glm::vec4 colorsTonemapper[] = {{0.6,0.9,0.6,1}, {0.6,0.9,0.6,1}, {0.7,0.8,0.6,1} , {0.4,0.8,0.4,1}};
	programData.ui.menuRenderer.toggleOptions("Tonemapper: ",
		"ACES|AgX|ZCAM|Uncharted|PBR neutral", &getShadingSettings().tonemapper,
		true, {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65}, nullptr, programData.ui.buttonTexture,
		{(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65},
		"The tonemapper is the thing that displays the final color\n\
-Aces: a filmic look.\n-AgX: a more dull neutral look.\n-ZCAM a verey neutral and vanila look\n   preserves colors, slightly more expensive.\n-Unchrated :))");
	programData.renderer.shadingSettings.tonemapper = getShadingSettings().tonemapper;

	if (programData.ui.menuRenderer.Button("Reset settings...", {(float)0x7F / 255.0f, (float)0x7F / 255.0f, (float)0x7F / 255.0f, 0.65}, programData.ui.buttonTexture))
	{
		getShadingSettings().toneMapSaturation = 1;
		getShadingSettings().toneMapVibrance = 1;
		getShadingSettings().toneMapGamma = 1;
		getShadingSettings().toneMapShadowBoost = 0;
		getShadingSettings().toneMapHighlightBoost = 0;
		getShadingSettings().vignette = 0.15f;
		getShadingSettings().toneMapLift = glm::vec3(0.5);
		getShadingSettings().toneMapGain = glm::vec3(0.5);
	}

	programData.ui.menuRenderer.sliderFloat("Vignette", &getShadingSettings().vignette, 0, 1, DEFAULT_SLIDER_TRANSPARENT);
	programData.ui.menuRenderer.sliderFloat("Saturation", &getShadingSettings().toneMapSaturation, 0, 2, DEFAULT_SLIDER_TRANSPARENT);
	programData.ui.menuRenderer.sliderFloat("Vibrance", &getShadingSettings().toneMapVibrance, 0, 2, DEFAULT_SLIDER_TRANSPARENT);
	programData.ui.menuRenderer.sliderFloat("Gamma", &getShadingSettings().toneMapGamma, 0.1, 2, DEFAULT_SLIDER_TRANSPARENT);
	programData.ui.menuRenderer.sliderFloat("Shadow Boost", &getShadingSettings().toneMapShadowBoost, -1, 1, DEFAULT_SLIDER_TRANSPARENT);
	programData.ui.menuRenderer.sliderFloat("Highlight Boost", &getShadingSettings().toneMapHighlightBoost, -1, 1, DEFAULT_SLIDER_TRANSPARENT);
	

	programData.ui.menuRenderer.colorPicker("Lift", &getShadingSettings().toneMapLift[0], DEFAULT_COLOR_PICKER_TRANSPARENT);
	programData.ui.menuRenderer.colorPicker("Gain", &getShadingSettings().toneMapGain[0], DEFAULT_COLOR_PICKER_TRANSPARENT);

	programData.ui.menuRenderer.EndMenu();

#pragma endregion






	programData.ui.menuRenderer.newColum(2);

	programData.ui.menuRenderer.Text("", {});
	
	programData.ui.menuRenderer.sliderInt("Chunk building extra threads", 
		&getShadingSettings().workerThreadsForBaking,
		0, 10, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);

	programData.ui.menuRenderer.toggleOptions("Chunk building: ", "in the frame|alongside",
		&getShadingSettings().asyncChunkBaking, true, Colors_White, 0, programData.ui.buttonTexture,
		Colors_Gray,
		"Where chunks are built\n-In the frame: each frame waits for the chunks it builds.\n\
-Alongside: the extra threads build chunks while frames go on; new land shows a frame or two later. Needs at least one extra thread.");

	programData.ui.menuRenderer.toggleOptions("Greedy meshing: ", "off|on",
		&getShadingSettings().greedyMeshing, true, Colors_White, 0, programData.ui.buttonTexture,
		Colors_Gray,
		"How chunks are built\n-Off: one face per block side.\n\
-On: matching faces side by side are merged into one, so there are fewer to draw. Off while the PSX look is on.");

	displayTexturePacksSettingsMenuButton(programData);

#pragma region SSR
	programData.ui.menuRenderer.BeginMenu("Screen Space Reflections", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("Screen Space Reflections settings...", Colors_White);

	programData.ui.menuRenderer.toggleOptions("SSR: ", "OFF|ON", &getShadingSettings().SSR, true, Colors_White, 0, programData.ui.buttonTexture,
		Colors_Gray);

	if (getShadingSettings().SSR)
	{
		programData.ui.menuRenderer.toggleOptions("Half size: ", "OFF|ON", &getShadingSettings().halfSizeReflections, true,
			Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
			"Water, glass and ice\n-On: their reflections are worked out at half size, a little softer and much faster.\n\
-Off: every pixel works out its own.");
		if (getShadingSettings().halfSizeReflections)
		{
			programData.ui.menuRenderer.toggleOptions("Rays: ", "STEPS|HI-Z", &getShadingSettings().hizReflections, true,
				Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
				"How the half-size reflections find what they mirror\n-Hi-Z: they skip open space a block of the screen at a time, faster.\n\
-Steps: they walk in steps, as before.");
		}
	};

	programData.ui.menuRenderer.EndMenu();
#pragma endregion


	//programData.menuRenderer.BeginMenu("Volumetric", Colors_Gray, programData.buttonTexture);
	//programData.menuRenderer.Text("Volumetric Settings...", Colors_White);
	// The horizon fog, in the sky's colour, that hides the chunks still
	// being drawn. (GL's near haze, the fogGradient, is in the debug
	// window's "normal fog".)
	programData.ui.menuRenderer.sliderFloat("Horizon fog",
		&getShadingSettings().horizonFog,
		0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);
	// How much leaf blocks' sides catch the sun (0: only their tops at noon).
	programData.ui.menuRenderer.sliderFloat("Sunlit leaves",
		&getShadingSettings().sunlitLeaves,
		0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray,
		programData.ui.buttonTexture, Colors_White);
	//programData.menuRenderer.EndMenu();


	static glm::vec4 colorsShadows[] = {{0.0,1,0.0,1}, {0.8,0.6,0.6,1}, {0.9,0.3,0.3,1}};
	programData.ui.menuRenderer.toggleOptions("Shadows: ", "Off|Hard|Soft",
		&getShadingSettings().shadows, true,
		Colors_White, colorsShadows, programData.ui.buttonTexture,
		Colors_Gray, "Shadows can affect the performance significantly."
	);


	programData.ui.menuRenderer.ToggleButton("FXAA", Colors_White, &getShadingSettings().FXAA, programData.ui.buttonTexture,
		Colors_Gray);

	programData.ui.menuRenderer.toggleOptions("Temporal AA: ", "OFF|ON", &getShadingSettings().taa, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"On: far grass and flowers stop shimmering as you move, a little softer. Not with the PSX look.");

	programData.ui.menuRenderer.toggleOptions("Depth of field: ", "OFF|ON", &getShadingSettings().depthOfField, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"On: the camera focuses on what you look at; the far distance always stays a little soft.");

	// Roadmap F2.
	programData.ui.menuRenderer.toggleOptions("Render scale: ", "100%|75%|50%", &getShadingSettings().renderScale,
		true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"The world drawn at this share of the screen's size, then stretched onto it.\n"
		"Lower is faster and softer; the HUD and menus stay sharp.");

	programData.ui.menuRenderer.toggleOptions("Full screen: ", "OFF|ON", &getShadingSettings().fullScreen, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"On: the game fills the screen it is on, and opens that way. F11 switches it too.");

	// Roadmap F5.
	programData.ui.menuRenderer.toggleOptions("Vsync: ", "OFF|ON", &getShadingSettings().vsync, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
		"On: no tearing, but a frame a little too slow waits for the next refresh.\n"
		"Off: every frame is shown as soon as it is done, with tearing.");
	if (!getShadingSettings().vsync)
	{
		programData.ui.menuRenderer.toggleOptions("Frame cap: ", "NONE|DISPLAY RATE|60", &getShadingSettings().frameCap,
			true, Colors_White, 0, programData.ui.buttonTexture, Colors_Gray,
			"Holds the frame rate steady: frames come evenly, still with tearing.");
	}


}

glm::ivec4 shrinkPercentage(glm::ivec4 dimensions, glm::vec2 p)
{
	glm::vec4 b = dimensions;

	b.x += (b.z * p.x) / 2.f;
	b.y += (b.w * p.y) / 2.f;

	b.z *= (1.f - p.x);
	b.w *= (1.f - p.y);

	dimensions = b;
	return dimensions;
}

bool texturePackDirty = 1;
int leftAdvance = 0;
int rightAdvance = 0;
std::vector<std::filesystem::path> loadedTexturePacks;
std::unordered_map<std::string, gl2d::Texture> logoTextures;

// The packs in use, first to last. The first pack with a texture wins it, so
// a pack added in the menu goes to the front: it is on top of the list and
// replaces what the packs already in use have. Saved in
// playerSettings/texturePacks.txt, a name a line.
std::vector<std::filesystem::path> usedTexturePacks{"ourcraft"};

static const char *texturePackChoiceFile = RESOURCES_PATH "../playerSettings/texturePacks.txt";

static void saveTexturePackChoice()
{
	std::ofstream file(texturePackChoiceFile);
	for (auto &t : usedTexturePacks) { file << t.string() << "\n"; }
}

void loadTexturePackChoice()
{
	std::ifstream file(texturePackChoiceFile);
	if (!file.is_open()) { return; } // the first run: the default pack

	usedTexturePacks.clear();
	std::string name;
	while (std::getline(file, name))
	{
		// A pack deleted since is dropped, rather than kept as an empty entry.
		if (!name.empty() && std::filesystem::is_directory(std::filesystem::path(RESOURCES_PATH "texturePacks") / name))
		{
			usedTexturePacks.push_back(name);
		}
	}
	texturePackDirty = true;
}

void displaySavedSettingsMenuButton(ProgramData &programData);

void displaySettingsMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Settings", Colors_Gray, programData.ui.buttonTexture);

	displaySettingsMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}

void displaySettingsMenu(ProgramData &programData)
{

	programData.ui.menuRenderer.Text("Settings", Colors_White);

	displayRenderSettingsMenuButton(programData);
	
	displayVolumeMenuButton(programData);

	displaySavedSettingsMenuButton(programData);

	programData.ui.menuRenderer.Text("The debug windows (client controll, Profiler, Server window). F9 shows or hides them in game (fn+F9 on a Mac).",
		Colors_White);
	programData.ui.menuRenderer.toggleOptions("Debug menus: ", "HIDDEN|SHOWN", &getShadingSettings().debugMenus, true,
		Colors_White, 0, programData.ui.buttonTexture, Colors_Gray);
}

// ---- Saved settings (2026-11-26) -------------------------------------------

static const std::filesystem::path playerSettingsFolder = RESOURCES_PATH "../playerSettings";
static const std::filesystem::path savedSettingsFolder = playerSettingsFolder / "saved";

// A name made safe for a folder: letters, digits, spaces, - and _ kept,
// the rest dropped, trimmed, at most 40 characters.
static std::string cleanSettingsName(const std::string &name)
{
	std::string clean;
	for (char c : name)
	{
		if (std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_') { clean += c; }
	}
	const size_t first = clean.find_first_not_of(' ');
	if (first == std::string::npos) { return ""; }
	clean = clean.substr(first, clean.find_last_not_of(' ') - first + 1);
	if (clean.size() > 40) { clean.resize(40); }
	return clean;
}

std::vector<std::string> savedSettingsNames()
{
	std::vector<std::string> names;
	std::error_code error;
	for (auto &entry : std::filesystem::directory_iterator(savedSettingsFolder, error))
	{
		if (entry.is_directory()) { names.push_back(entry.path().filename().string()); }
	}
	std::sort(names.begin(), names.end());
	return names;
}

std::string saveAllSettings(const std::string &nameIn)
{
	const std::string name = cleanSettingsName(nameIn);
	if (name.empty()) { return "Give the settings a name (letters, digits, spaces, - or _)"; }

	// What is on screen written out first, so the files hold all of it.
	saveShadingSettings();
	AudioEngine::saveSettings();

	const std::filesystem::path folder = savedSettingsFolder / name;
	std::error_code error;
	const bool replaced = std::filesystem::exists(folder, error);
	std::filesystem::remove_all(folder, error);
	std::filesystem::create_directories(folder, error);
	if (error) { return "Could not make the folder for " + name; }
	int copied = 0;
	for (auto &entry : std::filesystem::directory_iterator(playerSettingsFolder, error))
	{
		if (!entry.is_regular_file() || entry.path().filename().string()[0] == '.') { continue; }
		std::filesystem::copy_file(entry.path(), folder / entry.path().filename(),
			std::filesystem::copy_options::overwrite_existing, error);
		if (error) { return "Could not save " + entry.path().filename().string(); }
		copied++;
	}
	if (copied == 0) { return "There were no settings to save"; }
	return (replaced ? "Saved all settings over \"" : "Saved all settings as \"") + name + "\"";
}

std::string loadAllSettings(ProgramData &programData, const std::string &nameIn)
{
	const std::string name = cleanSettingsName(nameIn);
	const std::filesystem::path folder = savedSettingsFolder / name;
	std::error_code error;
	if (name.empty() || !std::filesystem::is_directory(folder, error))
	{
		return "No saved settings called \"" + nameIn + "\"";
	}
	for (auto &entry : std::filesystem::directory_iterator(folder, error))
	{
		if (!entry.is_regular_file()) { continue; }
		std::filesystem::copy_file(entry.path(), playerSettingsFolder / entry.path().filename(),
			std::filesystem::copy_options::overwrite_existing, error);
		if (error) { return "Could not load " + entry.path().filename().string(); }
	}

	loadShadingSettings();
	AudioEngine::loadSettingsOrSetToDefaultIfFail();
	loadTexturePackChoice();
	// The renderer keeps its own copy of these few (initGame copies them
	// the same way at the start).
	{
		auto &s = programData.renderer.shadingSettings;
		auto &loadedS = getShadingSettings();
		s.exposure = loadedS.exposure;
		s.fogGradientUnderWater = loadedS.fogGradientUnderWater;
		s.tonemapper = loadedS.tonemapper;
		s.underWaterColor = loadedS.underWaterColor;
		s.underwaterDarkenDistance = loadedS.underwaterDarkenDistance;
		s.underwaterDarkenStrength = loadedS.underwaterDarkenStrength;
		s.waterColor = loadedS.waterColor;
	}
	return "Loaded all settings from \"" + name + "\"";
}

std::string deleteSavedSettings(const std::string &nameIn)
{
	const std::string name = cleanSettingsName(nameIn);
	const std::filesystem::path folder = savedSettingsFolder / name;
	std::error_code error;
	if (name.empty() || !std::filesystem::is_directory(folder, error))
	{
		return "No saved settings called \"" + nameIn + "\"";
	}
	std::filesystem::remove_all(folder, error);
	return error ? "Could not delete \"" + name + "\"" : "Deleted the saved settings \"" + name + "\"";
}

bool handleSettingsChatCommand(ProgramData &programData, const std::string &line, std::string &reply)
{
	auto startsWith = [&](const char *word)
	{
		const size_t n = std::strlen(word);
		return line.compare(0, n, word) == 0 && (line.size() == n || line[n] == ' ');
	};
	auto rest = [&](size_t from) { return from < line.size() ? cleanSettingsName(line.substr(from)) : std::string(); };
	auto listLine = [&]()
	{
		const auto names = savedSettingsNames();
		if (names.empty()) { return std::string("No saved settings yet: /settings save <name>"); }
		std::string text = "Saved settings:";
		for (size_t i = 0; i < names.size(); i++) { text += (i ? ", " : " ") + names[i]; }
		return text;
	};

	if (startsWith("/saveall")) { reply = saveAllSettings(rest(8)); return true; }
	if (startsWith("/loadall")) { reply = loadAllSettings(programData, rest(8)); return true; }
	if (!startsWith("/settings")) { return false; }

	std::istringstream words(line.substr(9));
	std::string verb;
	words >> verb;
	std::string name;
	std::getline(words, name);
	if (verb == "save") { reply = saveAllSettings(name); }
	else if (verb == "load") { reply = loadAllSettings(programData, name); }
	else if (verb == "delete") { reply = deleteSavedSettings(name); }
	else if (verb == "list" || verb.empty()) { reply = listLine(); }
	else { reply = "Usage: /settings save <name>, load <name>, delete <name> or list"; }
	return true;
}

void displaySavedSettingsMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Saved settings", Colors_Gray, programData.ui.buttonTexture);

	static char name[41] = {};
	static std::string message;

	programData.ui.menuRenderer.Text("Save all settings (graphics, color grading, grass, sound, texture packs) under a name, and load them back later.", Colors_White);
	programData.ui.menuRenderer.InputText("Name:", name, sizeof(name), Colors_Gray, programData.ui.buttonTexture);
	if (cleanSettingsName(name).empty())
	{
		programData.ui.menuRenderer.Button("Type a name to save all", {0.6f, 0.4f, 0.4f, 1}, programData.ui.buttonTexture);
	}
	else if (programData.ui.menuRenderer.Button("Save all as \"" + cleanSettingsName(name) + "\"", Colors_Gray, programData.ui.buttonTexture))
	{
		message = saveAllSettings(name);
	}
	if (!message.empty()) { programData.ui.menuRenderer.Text(message, Colors_White); }

	const auto names = savedSettingsNames();
	if (!names.empty()) { programData.ui.menuRenderer.Text("Load:", Colors_White); }
	for (const std::string &saved : names)
	{
		if (programData.ui.menuRenderer.Button("Load \"" + saved + "\"", Colors_Gray, programData.ui.buttonTexture))
		{
			message = loadAllSettings(programData, saved);
		}
	}
	programData.ui.menuRenderer.Text("In chat: /settings save <name>, /settings load <name>, /settings list, /settings delete <name>.", Colors_White);

	programData.ui.menuRenderer.EndMenu();
}

bool shouldReloadTexturePacks()
{
	return texturePackDirty;
}

std::vector<std::filesystem::path> getUsedTexturePacksAndResetFlag()
{
	texturePackDirty = false;
	return usedTexturePacks;
}

bool isTexturePackUsed(std::string t)
{
	for (auto &t2 : usedTexturePacks)
	{
		if (t == t2) { return true; }
	}
	return false;
}

void useTexturePack(std::string t)
{
	if (!isTexturePackUsed(t))
	{
		usedTexturePacks.insert(usedTexturePacks.begin(), t);
		texturePackDirty = true;
		saveTexturePackChoice();
	}
}

void unuseTexturePack(std::string t)
{
	auto f = std::find(usedTexturePacks.begin(), usedTexturePacks.end(), t);

	if (f != usedTexturePacks.end())
	{
		usedTexturePacks.erase(f);
		texturePackDirty = true;
		saveTexturePackChoice();
	}
}

void displayTexturePacksSettingsMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Textures Packs", Colors_Gray, programData.ui.buttonTexture);

	displayTexturePacksSettingsMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}


void openFolder(const char *path)
{
	//TODO!
#if defined(_WIN32) || defined(_WIN64)
	std::string command = "explorer ";
	command += path;
	system(command.c_str());
#elif defined(__APPLE__) || defined(__MACH__)
	std::string command = "open ";
	command += path;
	system(command.c_str());
#elif defined(__linux__)
	std::string command = "xdg-open ";
	command += path;
	system(command.c_str());
#else
	
#endif
}

inline void stubErrorFunc(const char *msg, void *userDefinedData)
{
	
}


bool renderButton(gl2d::Renderer2D &renderer,
	gl2d::Texture buttonTexture,
	glm::ivec4 box, const std::string &text = "", gl2d::Font *f = 0)
{
	bool hovered = 0;
	bool held = 0;
	bool released = 0;
	auto cursorPos = crt::mouseOnPicture();

	if (glui::aabb(box, cursorPos))
	{
		hovered = 1;

		if (platform::isLMouseHeld())
		{
			held = 1;
		}
		else if (platform::isLMouseReleased())
		{
			released = 1;
		}
	}

	if (held)
	{
		box.y += 10;
	}

	if (buttonTexture.id)
	{

		auto color = Colors_Gray;

		if (hovered)
		{
			color += glm::vec4(0.1, 0.1, 0.1, 0);
		}

		renderer.render9Patch(box,
			20, color, {}, 0, buttonTexture,
			GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});
	}

	if (text.size() && f)
	{
		glui::renderText(renderer, text, *f, box, Colors_White, 0, true, true);
	}

	return released;
};


void displayTexturePacksSettingsMenu(ProgramData &programData)
{
	std::error_code err;


	programData.ui.menuRenderer.Text("Texture packs...", Colors_White);

	//todo
	//if (programData.ui.menuRenderer.Button("Open Folder", Colors_Gray))
	//{
	//	if (!std::filesystem::exists(RESOURCES_PATH "texturePacks"))
	//	{
	//		std::filesystem::create_directories(RESOURCES_PATH "texturePacks", err);
	//	}
	//	
	//	openFolder(RESOURCES_PATH "texturePacks");
	//}


	glm::vec4 customWidgetTransform = {};
	programData.ui.menuRenderer.CustomWidget(169, &customWidgetTransform);



	//programData.ui.menuRenderer.cu
	auto &renderer = programData.ui.renderer2d;


	auto renderBox = [&](glm::vec4 c)
	{
		renderer.render9Patch(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f)(),
			20, c, {}, 0, programData.ui.buttonTexture, GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});
	};

	if (programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].size()
		&& programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].back() == "Textures Packs"
		)
	{

		std::vector<std::filesystem::path> allTexturePacks;

		if (!std::filesystem::exists(RESOURCES_PATH "texturePacks"))
		{
			std::filesystem::create_directories(RESOURCES_PATH "texturePacks", err);
		}

		for (auto const &d : std::filesystem::directory_iterator{RESOURCES_PATH "texturePacks", err})
		{
			if (d.is_directory())
			{
				allTexturePacks.push_back(d.path().filename());
			}
		}

		//load logo textures
		gl2d::setErrorFuncCallback(stubErrorFunc);
		for (auto &pack : allTexturePacks)
		{
			auto file = pack;
			file = (RESOURCES_PATH "texturePacks") / file;
			file /= "logo.png";

			if (logoTextures.find(pack.string()) == logoTextures.end())
			{
				gl2d::Texture t;
				t.loadFromFile(file.string().c_str());

				if (!t.id)
				{
					file = pack;
					file = (RESOURCES_PATH "texturePacks") / file;
					file /= "pack.png";
					t.loadFromFile(file.string().c_str(), true);

				}

				logoTextures[pack.string()] = t;
			}
		}
		gl2d::setErrorFuncCallback(gl2d::defaultErrorFunc);
		//TODO delete unused entries


		auto listImplementation = [&](bool left)
		{
			std::vector<std::filesystem::path> *listPacks = 0;
			int *advance = 0;
			//buttons
			glm::ivec4 b;
			if (left)
			{
				b = glui::Box().xLeft().yTop().
					xDimensionPercentage(0.5).yDimensionPercentage(1).shrinkPercentage({0.05,0.05});
				listPacks = &allTexturePacks;
				advance = &leftAdvance;
			}
			else
			{
				b = glui::Box().xRight().yTop().
					xDimensionPercentage(0.5).yDimensionPercentage(1).shrinkPercentage({0.05,0.05});
				listPacks = &usedTexturePacks;
				advance = &rightAdvance;
			}

			glui::Frame f(b);

			float buttonSize = glui::Box().xLeft().yTop().xDimensionPercentage(0.1)().z;

			auto currentUpperBox = glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f)();

			//center
			{

				glui::Frame f(glui::Box().xCenter().yCenter().
					xDimensionPercentage(1).
					yDimensionPixels(currentUpperBox.w - buttonSize * 2)());

				auto currentBox = glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f)();

				//renderer.renderRectangle(,
				//	{0,1,0,0.2});

				renderBox({0.6,0.6,0.6,0.5});

				int height = currentBox.w - 10;

				int maxH = std::min(height, int(currentBox.z * 0.2));

				auto defaultB = glui::Box().xLeft().yTop().xDimensionPercentage(1).yDimensionPixels(maxH)();
				defaultB.y += 10;

				auto renderOneTeturePack = [&](glm::ivec4 box,
					std::string name)
				{
					box = shrinkPercentage(box, {0.1,0.05});

					renderer.render9Patch(box,
						20, {0.6,0.6,0.6,0.9}, {}, 0, programData.ui.buttonTexture,
						GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});

					{
						glui::Frame f(box);

						auto button = glui::Box().xRight().yTop().yDimensionPercentage(1.f).xDimensionPixels(buttonSize)();
						if (renderButton(renderer, programData.ui.buttonTexture, button))
						{
							if (left)
							{
								useTexturePack(name);
							}
							else
							{
								unuseTexturePack(name);
							}
						}

						auto icon = glui::Box().xLeft().yTop().yDimensionPercentage(1.f).xDimensionPixels(box.w)();

						if (logoTextures[name].id)
						{
							glui::renderTexture(renderer, shrinkPercentage(icon, {0.1,0.1}),
								logoTextures[name], Colors_White, GL2D_DefaultTextureCoords);
						}
						else
						{
							glui::renderTexture(renderer, shrinkPercentage(icon, {0.1,0.1}),
								programData.defaultCover, Colors_White, GL2D_DefaultTextureCoords);
						}


						auto text = icon;
						text.x += icon.z;
						text.z = button.x - text.x;

						glui::renderText(renderer, name, programData.ui.font, text, Colors_White, true);
					}


				};

				int canRenderCount = height / defaultB.w;

				int overflow = listPacks->size() - canRenderCount;
				if (overflow < 0) { overflow = 0; }
				if (*advance > overflow) { *advance = overflow; }

				for (int i = 0; i < listPacks->size(); i++)
				{
					if (i >= canRenderCount) { break; }

					renderOneTeturePack(defaultB, (*listPacks)[i + *advance].filename().string());
					defaultB.y += defaultB.w;
				}


			}

			//bottom button
			{
				auto currentDownBox = glui::Box().xLeft().yBottom().xDimensionPercentage(1).yDimensionPixels(buttonSize)();

				if (renderButton(renderer, programData.ui.buttonTexture, currentDownBox))
				{
					(*advance)++;
				}
			}

			//top button
			{
				auto currentUpperBox = glui::Box().xLeft().yTop().xDimensionPercentage(1).yDimensionPixels(buttonSize)();

				if (renderButton(renderer, programData.ui.buttonTexture, currentUpperBox))
				{
					(*advance)--;
				}
			}

			if (*advance < 0) { *advance = 0; }

		};
		

		glui::Frame f({0,0,renderer.windowW, renderer.windowH});

		{
			float ySize = renderer.windowH - customWidgetTransform.y - customWidgetTransform.w/2.f;

			glui::Frame f(glui::Box().xCenter().yTop(customWidgetTransform.y).
				yDimensionPixels(ySize).xDimensionPercentage(0.9)());

			//renderer.renderRectangle(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f),
			//	{1,0,0,0.2});
			renderBox({0.2,0.2,0.2,0.4});

			//left
			{
				listImplementation(true);
			}

			//rioght
			{
				listImplementation(false);
			}

		}

	}
}

std::string currentSkinSelected = "";

gl2d::Texture currentTextureLoaded;
std::string currentTextureLoadedName = "";

void loadTexture()
{

	if (currentTextureLoadedName != currentSkinSelected || !currentTextureLoaded.id)
	{
		currentTextureLoaded.cleanup();
	}

	if(!currentTextureLoaded.id)
	{
		currentTextureLoadedName = currentSkinSelected;

		if (currentTextureLoadedName == "")
		{
			currentTextureLoaded
				= loadPlayerSkin(RESOURCES_PATH "assets/models/steve.png");
		}
		else
		{
			currentTextureLoaded
				= loadPlayerSkin((RESOURCES_PATH "skins/" + currentTextureLoadedName + ".png").c_str());
		}
	}

}

std::string getSkinName()
{
	return currentSkinSelected;
}

ShadingSettings shadingSettings;
ShadingSettings shadingSettingsLastFrame;

ShadingSettings &getShadingSettings()
{
	return shadingSettings;
}

SettingOverrides &settingOverrides()
{
	static SettingOverrides overrides;
	return overrides;
}

static int environmentInt(const char *name, int fallback)
{
	const char *env = std::getenv(name);
	return env ? std::atoi(env) : fallback;
}

int viewDistanceInEffect()
{
	static const int environment = environmentInt("OURCRAFT_VIEW_DISTANCE", 0);
	if (environment > 0) { return environment; }
	if (settingOverrides().viewDistance > 0) { return glm::clamp(settingOverrides().viewDistance, 1, 50); }
	return shadingSettings.viewDistance;
}

bool asyncChunkBakingInEffect()
{
	static const int environment = environmentInt("OURCRAFT_ASYNC_BAKE", -1);
	if (environment >= 0) { return environment != 0; }
	return shadingSettings.asyncChunkBaking != 0;
}

bool greedyMeshingSettingInEffect()
{
	static const int environment = environmentInt("OURCRAFT_GREEDY", -1);
	if (environment >= 0) { return environment != 0; }
	return shadingSettings.greedyMeshing != 0;
}

int lodStrengthInEffect()
{
	static const int environment = environmentInt("OURCRAFT_LOD_STRENGTH", -1);
	if (environment >= 0) { return glm::clamp(environment, 0, 5); }
	if (settingOverrides().lodStrength >= 0) { return glm::clamp(settingOverrides().lodStrength, 0, 5); }
	return shadingSettings.lodStrength;
}

float renderScaleShare()
{
	static const float shares[3] = {1.f, 0.75f, 0.5f};
	return shares[glm::clamp(shadingSettings.renderScale, 0, 2)];
}

float grassReachBlocks()
{
	static const float reaches[4] = {24.f, 32.f, 40.f, 48.f};
	return reaches[glm::clamp(shadingSettings.grassReach, 0, 3)];
}

int grassDetailInEffect()
{
	if (settingOverrides().grassDetail >= 0) { return glm::clamp(settingOverrides().grassDetail, 0, 3); }
	return glm::clamp(shadingSettings.grassDetail, 0, 3);
}

bool checkIfShadingSettingsChangedForShaderReloads()
{
	shadingSettings.normalize();
	if (
		shadingSettings.shadows != shadingSettingsLastFrame.shadows ||
		shadingSettings.PBR != shadingSettingsLastFrame.PBR ||
		shadingSettings.useLights != shadingSettingsLastFrame.useLights ||
		shadingSettings.SSR != shadingSettingsLastFrame.SSR 
		)
	{
		shadingSettingsLastFrame = shadingSettings;
		return true;
	}

	return false;
}

#define SET_INT(x) data.setInt( #x, shadingSettings. x )
#define SET_VEC3(x) data.setRawData( #x, &shadingSettings. x [0], sizeof(shadingSettings. x) )
#define SET_FLOAT(x) data.setFloat( #x, shadingSettings. x )


void saveShadingSettings()
{

	shadingSettings.normalize();

	sfs::SafeSafeKeyValueData data;
	data.setInt("Version", 1);

	SET_INT(viewDistance);
	SET_INT(lodStrength);
	SET_INT(workerThreadsForBaking);
	SET_INT(asyncChunkBaking);
	SET_INT(greedyMeshing);
	SET_INT(tonemapper);
	SET_INT(shadows);
	SET_INT(waterType);
	SET_INT(PBR);
	SET_INT(SSR);
	SET_INT(halfSizeReflections);
	SET_INT(hizReflections);
	SET_INT(maxLights);
	SET_INT(useLights);
	SET_INT(bloom);
	SET_FLOAT(lightsStrength);

	SET_VEC3(waterColor);
	SET_VEC3(underWaterColor);

	SET_FLOAT(underwaterDarkenStrength);
	SET_FLOAT(underwaterDarkenDistance);
	SET_FLOAT(fogGradientUnderWater);
	SET_FLOAT(bloomTresshold);
	SET_FLOAT(bloomMultiplier);
	SET_INT(skyGlowOnWorld);
	// Saved as exposureV2 (2026-11-25): the color correction panel showed
	// this as the picture's exposure for a day, but it only reaches bloom
	// (added to the eye's exposure that gates it), and a value near minus
	// the eye's made bloom flicker over the whole sky. A value saved before
	// is left behind, so everyone opens on 0 once.
	data.setFloat("exposureV2", shadingSettings.exposure);
	SET_FLOAT(fogGradient);
	SET_FLOAT(horizonFog);
	SET_FLOAT(sunlitLeaves);


	SET_FLOAT(toneMapSaturation);
	SET_FLOAT(toneMapVibrance);
	SET_FLOAT(toneMapGamma);
	SET_FLOAT(toneMapShadowBoost);
	SET_FLOAT(toneMapHighlightBoost);
	SET_FLOAT(vignette);
	SET_INT(crt);
	SET_INT(crtIntensity);
	SET_INT(screenEffects);
	SET_INT(psxLook);
	SET_INT(psxAverage);
	SET_INT(taa);
	SET_INT(depthOfField);
	SET_INT(debugMenus);
	SET_INT(grassBlades);
	SET_INT(grassDetail);
	SET_INT(grassReach);
	SET_INT(grassShadows);
	SET_INT(grassSway);
	SET_INT(grassFlowers);
	SET_INT(grassFarCards);
	SET_INT(grassSunGlow);
	SET_INT(grassBands);
	SET_INT(grassSteadyBlades);
	SET_INT(grassFarPaint);
	SET_INT(grassTurf);
	SET_INT(grassTurfThin);
	SET_INT(grassFarTurfWalk);
	SET_INT(grassFarCardThick);
	SET_INT(grassFarCardColour);
	SET_INT(grassGroundFade);
	// Saved as grassStyleV2 (2026-11-22): the newest grass work is the
	// default, so a value saved before curved blades became it is left
	// behind and everyone opens on the default once.
	data.setInt("grassStyleV2", shadingSettings.grassStyle);
	SET_INT(vsync);
	SET_INT(frameCap);
	SET_INT(fullScreen);
	SET_INT(renderScale);
	SET_VEC3(toneMapLift);
	SET_VEC3(toneMapGain);
	SET_INT(colorCorrection);
	// Per channel since 2026-11-25: new keys (the old ones held one float).
	data.setRawData("ccExposureRGB", &shadingSettings.ccExposure[0], sizeof(glm::vec3));
	data.setRawData("ccBrightnessRGB", &shadingSettings.ccBrightness[0], sizeof(glm::vec3));
	data.setRawData("ccContrastRGB", &shadingSettings.ccContrast[0], sizeof(glm::vec3));
	data.setRawData("ccMidpointRGB", &shadingSettings.ccMidpoint[0], sizeof(glm::vec3));
	SET_FLOAT(ccTemperature);
	SET_FLOAT(ccTint);
	SET_VEC3(ccFilter);
	SET_FLOAT(ccFilterIntensity);
	SET_FLOAT(sharpenNear);
	SET_FLOAT(sharpenFar);
	SET_FLOAT(sharpenNearDistance);
	SET_FLOAT(sharpenFarDistance);
	SET_FLOAT(chromaticAberration);
	SET_FLOAT(filmGrain);
	SET_FLOAT(grainShadows);
	SET_FLOAT(grainMidtones);
	SET_FLOAT(grainHighlights);
	SET_FLOAT(grainSize);
	SET_INT(gradePreset);
	SET_FLOAT(gradeWarmth);
	SET_FLOAT(gradeTint);
	data.setRawData("gradeContrastRGB", &shadingSettings.gradeContrast[0], sizeof(glm::vec3));
	data.setRawData("gradeToeRGB", &shadingSettings.gradeToe[0], sizeof(glm::vec3));
	data.setRawData("gradeShoulderRGB", &shadingSettings.gradeShoulder[0], sizeof(glm::vec3));
	data.setRawData("gradeShadowsRGB", &shadingSettings.gradeShadows[0], sizeof(glm::vec3));
	data.setRawData("gradeMidtonesRGB", &shadingSettings.gradeMidtones[0], sizeof(glm::vec3));
	data.setRawData("gradeHighlightsRGB", &shadingSettings.gradeHighlights[0], sizeof(glm::vec3));
	SET_VEC3(gradeShadowColor);
	SET_VEC3(gradeMidtoneColor);
	SET_VEC3(gradeHighlightColor);
	SET_FLOAT(gradeShadowAmount);
	SET_FLOAT(gradeMidtoneAmount);
	SET_FLOAT(gradeHighlightAmount);
	SET_FLOAT(gradeSaturation);
	SET_FLOAT(gradeColorBoost);
	for (int i = 0; i < 3; i++)
	{
		const std::string name = i == 0 ? "gradePop" : "gradePop" + std::to_string(i + 1);
		data.setRawData((name + "Color").c_str(), &shadingSettings.gradePopColor[i][0], sizeof(glm::vec3));
		data.setFloat((name + "Amount").c_str(), shadingSettings.gradePopAmount[i]);
		data.setFloat((name + "Width").c_str(), shadingSettings.gradePopWidth[i]);
	}
	SET_FLOAT(gradeDensity);
	SET_INT(gradeThroughHaze);
	SET_INT(nightGrade);
	SET_FLOAT(nightSaturation);
	SET_FLOAT(nightVibrance);
	SET_FLOAT(nightGamma);
	SET_FLOAT(nightWarmth);
	SET_FLOAT(nightExposure);
	SET_FLOAT(gradePrintFilm);
	SET_FLOAT(gradeHalation);
	SET_FLOAT(gradeHalationSize);
	SET_FLOAT(gradeHalationThreshold);
	data.setRawData("gradeHueShift", shadingSettings.gradeHueShift, sizeof(shadingSettings.gradeHueShift));
	data.setRawData("gradeHueSat", shadingSettings.gradeHueSat, sizeof(shadingSettings.gradeHueSat));
	data.setRawData("gradeHueLum", shadingSettings.gradeHueLum, sizeof(shadingSettings.gradeHueLum));

	data.setBool("FXAA", shadingSettings.FXAA);



	sfs::safeSave(data, RESOURCES_PATH "../playerSettings/renderSettings", 0);

}

#undef SET_INT
#undef SET_VEC3
#undef SET_FLOAT



#define GET_INT(x) data.getInt( #x, shadingSettings. x )
#define GET_VEC3(x) data.setRawData( #x, &shadingSettings. x [0], sizeof(shadingSettings. x) )
#define GET_FLOAT(x) data.getFloat( #x, shadingSettings. x )
void loadShadingSettings()
{

	shadingSettings = ShadingSettings{};

	sfs::SafeSafeKeyValueData data;

	if (sfs::safeLoad(data, RESOURCES_PATH "../playerSettings/renderSettings", 0) == sfs::noError)
	{
		GET_INT(viewDistance);
		GET_INT(lodStrength);
		GET_INT(workerThreadsForBaking);
		GET_INT(asyncChunkBaking);
		GET_INT(greedyMeshing);
		GET_INT(tonemapper);
		GET_INT(shadows);
		GET_INT(waterType);
		GET_INT(PBR);
		GET_INT(SSR);
		GET_INT(halfSizeReflections);
		GET_INT(hizReflections);
		GET_INT(maxLights);
		GET_INT(bloom);
		GET_INT(useLights);
		GET_FLOAT(lightsStrength);

		GET_FLOAT(toneMapSaturation);
		GET_FLOAT(toneMapVibrance);
		GET_FLOAT(toneMapGamma);
		GET_FLOAT(toneMapShadowBoost);
		GET_FLOAT(toneMapHighlightBoost);
		GET_FLOAT(vignette);
		GET_INT(crt);
		GET_INT(crtIntensity);
		GET_INT(screenEffects);
		GET_INT(psxLook);
		GET_INT(psxAverage);
		GET_INT(taa);
		GET_INT(depthOfField);
		GET_INT(debugMenus);
		GET_INT(grassBlades);
		GET_INT(grassDetail);
		GET_INT(grassReach);
		GET_INT(grassShadows);
		GET_INT(grassSway);
		GET_INT(grassFlowers);
		GET_INT(grassFarCards);
		GET_INT(grassSunGlow);
		GET_INT(grassBands);
		GET_INT(grassSteadyBlades);
		GET_INT(grassFarPaint);
		GET_INT(grassTurf);
		GET_INT(grassTurfThin);
		GET_INT(grassFarTurfWalk);
		GET_INT(grassFarCardThick);
		GET_INT(grassFarCardColour);
		GET_INT(grassGroundFade);
		data.getInt("grassStyleV2", shadingSettings.grassStyle);
		GET_INT(vsync);
		GET_INT(frameCap);
		GET_INT(fullScreen);
		GET_INT(renderScale);


		void *rawData = 0;
		size_t dataSize = 0;
		data.getRawDataPointer("waterColor", rawData, dataSize);
		if (dataSize == sizeof(shadingSettings.waterColor))
			{ memcpy(&shadingSettings.waterColor[0], rawData, dataSize); }

		data.getRawDataPointer("underWaterColor", rawData, dataSize);
		if (dataSize == sizeof(shadingSettings.underWaterColor))
			{ memcpy(&shadingSettings.underWaterColor[0], rawData, dataSize); }

		data.getRawDataPointer("toneMapLift", rawData, dataSize);
		if (dataSize == sizeof(shadingSettings.toneMapLift))
			{ memcpy(&shadingSettings.toneMapLift[0], rawData, dataSize); }

		data.getRawDataPointer("toneMapGain", rawData, dataSize);
		if (dataSize == sizeof(shadingSettings.toneMapGain))
			{ memcpy(&shadingSettings.toneMapGain[0], rawData, dataSize); }

		data.getRawDataPointer("ccFilter", rawData, dataSize);
		if (dataSize == sizeof(shadingSettings.ccFilter))
			{ memcpy(&shadingSettings.ccFilter[0], rawData, dataSize); }
		GET_INT(colorCorrection);
		// Per channel since 2026-11-25 (ccExposureRGB etc.); a save from
		// before has one float under the old name, for all three.
		auto getChannels = [&](const char *key, const char *oldKey, glm::vec3 &value)
		{
			void *raw = 0;
			size_t size = 0;
			data.getRawDataPointer(key, raw, size);
			if (size == sizeof(glm::vec3)) { memcpy(&value[0], raw, size); return; }
			float single = value.r;
			if (data.getFloat(oldKey, single) == sfs::noError) { value = glm::vec3(single); }
		};
		getChannels("ccExposureRGB", "ccExposure", shadingSettings.ccExposure);
		getChannels("ccBrightnessRGB", "ccBrightness", shadingSettings.ccBrightness);
		getChannels("ccContrastRGB", "ccContrast", shadingSettings.ccContrast);
		getChannels("ccMidpointRGB", "ccMidpoint", shadingSettings.ccMidpoint);
		GET_FLOAT(ccTemperature);
		GET_FLOAT(ccTint);
		GET_FLOAT(ccFilterIntensity);
		GET_FLOAT(sharpenNear);
		GET_FLOAT(sharpenFar);
		GET_FLOAT(sharpenNearDistance);
		GET_FLOAT(sharpenFarDistance);
		GET_FLOAT(chromaticAberration);
		GET_FLOAT(filmGrain);
		GET_FLOAT(grainShadows);
		GET_FLOAT(grainMidtones);
		GET_FLOAT(grainHighlights);
		GET_FLOAT(grainSize);
		GET_INT(gradePreset);
		GET_FLOAT(gradeWarmth);
		GET_FLOAT(gradeTint);
		getChannels("gradeContrastRGB", "gradeContrast", shadingSettings.gradeContrast);
		getChannels("gradeToeRGB", "gradeToe", shadingSettings.gradeToe);
		getChannels("gradeShoulderRGB", "gradeShoulder", shadingSettings.gradeShoulder);
		getChannels("gradeShadowsRGB", "gradeShadows", shadingSettings.gradeShadows);
		getChannels("gradeMidtonesRGB", "gradeMidtones", shadingSettings.gradeMidtones);
		getChannels("gradeHighlightsRGB", "gradeHighlights", shadingSettings.gradeHighlights);
		for (auto [key, value] : {std::pair<const char *, glm::vec3 *>{"gradeShadowColor", &shadingSettings.gradeShadowColor},
			{"gradeMidtoneColor", &shadingSettings.gradeMidtoneColor},
			{"gradeHighlightColor", &shadingSettings.gradeHighlightColor}})
		{
			data.getRawDataPointer(key, rawData, dataSize);
			if (dataSize == sizeof(glm::vec3)) { memcpy(&(*value)[0], rawData, dataSize); }
		}
		GET_FLOAT(gradeShadowAmount);
		GET_FLOAT(gradeMidtoneAmount);
		GET_FLOAT(gradeHighlightAmount);
		GET_FLOAT(gradeSaturation);
		GET_FLOAT(gradeColorBoost);
		for (int i = 0; i < 3; i++)
		{
			const std::string name = i == 0 ? "gradePop" : "gradePop" + std::to_string(i + 1);
			data.getRawDataPointer((name + "Color").c_str(), rawData, dataSize);
			if (dataSize == sizeof(glm::vec3)) { memcpy(&shadingSettings.gradePopColor[i][0], rawData, dataSize); }
			data.getFloat((name + "Amount").c_str(), shadingSettings.gradePopAmount[i]);
			data.getFloat((name + "Width").c_str(), shadingSettings.gradePopWidth[i]);
		}
		GET_FLOAT(gradeDensity);
		GET_INT(gradeThroughHaze);
		GET_INT(nightGrade);
		GET_FLOAT(nightSaturation);
		GET_FLOAT(nightVibrance);
		GET_FLOAT(nightGamma);
		GET_FLOAT(nightWarmth);
		GET_FLOAT(nightExposure);
		GET_FLOAT(gradePrintFilm);
		GET_FLOAT(gradeHalation);
		GET_FLOAT(gradeHalationSize);
		GET_FLOAT(gradeHalationThreshold);
		for (auto [key, curve] : {std::pair<const char *, float *>{"gradeHueShift", shadingSettings.gradeHueShift},
			{"gradeHueSat", shadingSettings.gradeHueSat}, {"gradeHueLum", shadingSettings.gradeHueLum}})
		{
			void *raw = 0;
			size_t size = 0;
			data.getRawDataPointer(key, raw, size);
			if (size == sizeof(float) * 8) { memcpy(curve, raw, size); }
		}

		data.getBool("FXAA", shadingSettings.FXAA);

		GET_FLOAT(underwaterDarkenStrength);
		GET_FLOAT(underwaterDarkenDistance);
		GET_FLOAT(fogGradientUnderWater);
		data.getFloat("exposureV2", shadingSettings.exposure);

		GET_FLOAT(bloomTresshold);
		GET_FLOAT(bloomMultiplier);
		GET_INT(skyGlowOnWorld);
		GET_FLOAT(fogGradient);
		GET_FLOAT(horizonFog);
		GET_FLOAT(sunlitLeaves);

	}

	shadingSettings.normalize();

	//todo apply

}

#undef GET_INT
#undef GET_VEC3
#undef GET_FLOAT


void displaySkinSelectorMenu(ProgramData &programData)
{
	std::error_code err;

	programData.ui.menuRenderer.Text("Change Skin", Colors_White);

	//todo
	//if (programData.ui.menuRenderer.Button("Open Folder", Colors_Gray))
	//{
	//	if (!std::filesystem::exists(RESOURCES_PATH "texturePacks"))
	//	{
	//		std::filesystem::create_directories(RESOURCES_PATH "texturePacks", err);
	//	}
	//	
	//	openFolder(RESOURCES_PATH "texturePacks");
	//}

	glm::vec4 customWidgetTransform = {};
	programData.ui.menuRenderer.CustomWidget(170, &customWidgetTransform);

	//programData.ui.menuRenderer.cu
	auto &renderer = programData.ui.renderer2d;
	
	auto renderBox = [&](glm::vec4 c)
	{
		renderer.render9Patch(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f)(),
			20, c, {}, 0, programData.ui.buttonTexture, GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});
	};

	if (programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].size()
		&& programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].back() == "Change Skin"
		)
	{

		if (!std::filesystem::exists(RESOURCES_PATH "skins"))
		{
			std::filesystem::create_directories(RESOURCES_PATH "skins", err);
		}

		std::vector<std::string> skins;

		for (auto const &d : std::filesystem::directory_iterator{RESOURCES_PATH "skins", err})
		{
			if (!d.is_directory())
			{
				if (d.path().filename().extension() == ".png")
				{
					skins.push_back(d.path().filename().stem().string());
				}
			}
		}

		int posInVect = -1;
		if (currentSkinSelected == "")
		{
			posInVect = -1;
		}
		else
		{
			int index = 0;
			for(auto &s : skins)
			{
				if (s == currentSkinSelected)
				{
					currentSkinSelected = s;
					posInVect = index;
					break;
				}
				index++;
			}
		}

		

		glui::Frame f({0,0,renderer.windowW, renderer.windowH});
		{
			float ySize = renderer.windowH - customWidgetTransform.y - customWidgetTransform.w / 2.f;

			glui::Frame f(glui::Box().xCenter().yTop(customWidgetTransform.y).
				yDimensionPixels(ySize).xDimensionPercentage(0.9)());

			//renderer.renderRectangle(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f),
			//	{1,0,0,1.0});
			renderBox({0.4,0.4,0.4,0.5});


			auto textBox = glui::Box().xCenter().yBottom().xDimensionPercentage(1).yDimensionPercentage(0.2)();
			if (currentSkinSelected == "")
			{
				glui::renderText(renderer, "Default", programData.ui.font, textBox, Colors_White, true);
			}
			else
			{
				glui::renderText(renderer, currentSkinSelected, programData.ui.font, textBox, Colors_White, true);
			}

			auto center = glui::Box().xCenter().yCenter().yDimensionPercentage(0.5).xDimensionPercentage(0.5)();
			center.z = std::min(center.z, center.w);
			center = glui::Box().xCenter().yCenter().yDimensionPixels(center.z).xDimensionPixels(center.z)();

			loadTexture();
			if (currentTextureLoaded.id)
			{
				renderer.renderRectangle(center, currentTextureLoaded);
			}

			auto left = glui::Box().xLeft().yCenter().yDimensionPercentage(0.2).xAspectRatio(1.0)();
			auto right = glui::Box().xRight().yCenter().yDimensionPercentage(0.2).xAspectRatio(1.0)();

			//move cursor
			{
				if (renderButton(renderer, programData.ui.buttonTexture, left))
				{
					posInVect--;
				}

				if (renderButton(renderer, programData.ui.buttonTexture, right))
				{
					posInVect++;
				}

				if (posInVect < -1)
				{
					posInVect = skins.size() - 1;
				}

				if (posInVect >= skins.size())
				{
					posInVect = -1;
				}

				if (posInVect == -1)
				{
					currentSkinSelected = "";
				}
				else
				{
					currentSkinSelected = skins[posInVect];
				}
			}

		
		}
	}

}

void displaySkinSelectorMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Change Skin", Colors_Gray, programData.ui.buttonTexture);

	displaySkinSelectorMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}

void displayVolumeMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Audio Settings", Colors_Gray, programData.ui.buttonTexture);

	displayVolumeMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}

void displayVolumeMenu(ProgramData &programData)
{

	programData.ui.menuRenderer.Text("Audio Settings", Colors_White);

	programData.ui.menuRenderer.sliderFloat("Master Volume", &AudioEngine::getMasterVolume(), 0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray, programData.ui.buttonTexture, Colors_White);
	programData.ui.menuRenderer.newLine();
	programData.ui.menuRenderer.sliderFloat("Music Volume", &AudioEngine::getMusicVolume(), 0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray, programData.ui.buttonTexture, Colors_White);
	programData.ui.menuRenderer.sliderFloat("UI Volume", &AudioEngine::getUIVolume(), 0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray, programData.ui.buttonTexture, Colors_White);
	programData.ui.menuRenderer.sliderFloat("Sounds Volume", &AudioEngine::getSoundsVolume(), 0, 1, Colors_White, programData.ui.buttonTexture, Colors_Gray, programData.ui.buttonTexture, Colors_White);

}


void displayWorldSelectorMenuButton(ProgramData &programData)
{
	programData.ui.menuRenderer.BeginMenu("Play", Colors_Gray, programData.ui.buttonTexture);

	displayWorldSelectorMenu(programData);

	programData.ui.menuRenderer.EndMenu();
}


void displayWorldSelectorMenu(ProgramData &programData)
{
	auto &renderer = programData.ui.renderer2d;



	programData.ui.menuRenderer.Text("Select world", Colors_White);

	//programData.ui.menuRenderer.Button("Create new world", Colors_Gray, programData.ui.buttonTexture);
	programData.ui.menuRenderer.Text("", Colors_White);

	glm::vec4 customWidgetTransform = {};
	programData.ui.menuRenderer.CustomWidget(171, &customWidgetTransform);

	glui::Frame f({0,0,renderer.windowW, renderer.windowH});


	auto drawButton = [&](glm::vec4 transform, glm::vec4 color,
		const std::string &s)
	{
		return glui::drawButton(renderer, transform, color, s, programData.ui.font, programData.ui.buttonTexture,
			crt::mouseOnPicture(), platform::isLMouseHeld(), platform::isLMouseReleased());
	};

	auto drawBackground = [&]()
	{
		float rezolution = 256;
		glm::vec2 size{renderer.windowW, renderer.windowH};
		size /= 256.f;

		renderer.renderRectangle({0,0, renderer.windowW, renderer.windowH},
			programData.blocksLoader.backgroundTexture, {0.6,0.6,0.6,1}, {}, 0,
			{0,size.y, size.x, 0}
		);

	};

	static std::string selected = "";

	if (programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].size()
		&& programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].back() == "Play"
		)
	{

		drawBackground();

		//folder logic

		if (!std::filesystem::exists(RESOURCES_PATH "worlds"))
		{
			std::filesystem::create_directories(RESOURCES_PATH "worlds");
		}
			
		std::vector<std::filesystem::path> allWorlds;
		for (auto const &d : std::filesystem::directory_iterator{RESOURCES_PATH "worlds"})
		{
			if (d.is_directory())
			{
				allWorlds.push_back(d.path().filename());
			}
		}


		//center
		{
			float ySize = renderer.windowH - customWidgetTransform.y * 2;
			
			if (ySize > 50)
			{
				static int advance = 0;

				glui::Frame f(glui::Box().xCenter().yTop(customWidgetTransform.y).
					yDimensionPixels(ySize).xDimensionPercentage(1)());
				auto fullBox = glui::Box().xLeft().yTop().xDimensionPercentage(1.f).yDimensionPercentage(1.f)();

				float buttonH = customWidgetTransform.w;
				int maxElements = fullBox.w / buttonH;

				advance = std::max(advance, 0);
				int overflow = allWorlds.size() - maxElements;
				if (overflow < 0) { overflow = 0; }
				advance = std::min(advance, overflow);

				//background
				{
					float rezolution = 256;
					glm::vec2 size{fullBox.z, fullBox.w};
					size /= 256.f;

					float padding = advance * 0.4;

					renderer.renderRectangle(fullBox,
						programData.blocksLoader.backgroundTexture, {0.4,0.4,0.4,1}, {}, 0,
						{padding,size.y, size.x + padding, 0}
					);
				}

				//renderer.renderRectangle(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f),
				//	{1,0,0,1.0});

				glm::vec4 worldBox = fullBox;
				worldBox.w = buttonH;
				worldBox.z -= buttonH;

				for (int i = 0; i < maxElements; i++)
				{
					if (allWorlds.size() <= i + advance) { break; }

					auto s = allWorlds[i + advance].string();

					if (s == selected)
					{
						renderer.render9Patch(worldBox,
							20, {0.3,0.3,0.3,0.7}, {}, 0, programData.ui.buttonTexture,
							GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});
					}

					if (renderButton(renderer, {}, worldBox, s, &programData.ui.font))
					{
						selected = s;
					}

					worldBox.y += buttonH;
				}

				auto topButton = glui::Box().yTop().xRight().yDimensionPixels(buttonH).xDimensionPixels(buttonH)();
				auto bottomButton = glui::Box().yBottom().xRight().yDimensionPixels(buttonH).xDimensionPixels(buttonH)();

				if (renderButton(renderer, programData.ui.buttonTexture, topButton)) { advance--; }
				if (renderButton(renderer, programData.ui.buttonTexture, bottomButton)) { advance++; }

			}

		}

		//bottom
		{
			float ySize = customWidgetTransform.y;
			glui::Frame f(glui::Box().xCenter().yBottom().
				yDimensionPixels(ySize).xDimensionPercentage(1)());

			//renderer.renderRectangle(glui::Box().xCenter().yCenter().xDimensionPercentage(1).yDimensionPercentage(1.f),
			//	{0,1,0,1.0});


			//top
			{
				glui::Frame f(glui::Box().xCenter().yTop().
					yDimensionPercentage(0.5).xDimensionPercentage(1)());

				{
					auto leftButton = glui::Box().xLeft().yCenter().xDimensionPercentage(0.5).yDimensionPercentage(1)();
					if (drawButton(shrinkPercentage(leftButton, {0.1,0.05}), Colors_Gray, "Play Selected World"))
					{
						if (selected.size())
						{
							hostServer(selected);
						}

					}

					auto rightButton = glui::Box().xRight().yCenter().xDimensionPercentage(0.5).yDimensionPercentage(1)();
					if (drawButton(shrinkPercentage(rightButton, {0.1,0.05}), Colors_Gray, "Settings"))
					{
						


					}


				}

			}

			//bottom
			{
				glui::Frame f(glui::Box().xCenter().yBottom().
					yDimensionPercentage(0.5).xDimensionPercentage(1)());

				{
					auto leftButton = glui::Box().xLeft().yCenter().xDimensionPercentage(0.5).yDimensionPercentage(1)();
					if (drawButton(shrinkPercentage(leftButton, {0.1,0.05}), Colors_Gray, "Create a new world!"))
					{
						programData.ui.menuRenderer.StartManualMenu("Create world");
					}

					auto rightButton = glui::Box().xRight().yCenter().xDimensionPercentage(0.5).yDimensionPercentage(1)();
					if (drawButton(shrinkPercentage(rightButton, {0.1,0.05}), Colors_Gray, "Delete world"))
					{
						if (selected.size())
						{
							programData.ui.menuRenderer.StartManualMenu("Delete world");
						}
					}
				}


			}

		}

	}

	static char seed[12] = {};
	static char name[20] = {};
	static int currentIndex = 0; //0 normal, 1 super flat, 2 debug grass
	static WorldGeneratorSettings settings;
	static gl2d::Texture worldPreviewTexture;
	static WorldGenerator wg;
	if (wg.regionsHeightNoise == 0)
	{
		wg.init();
	}



	programData.ui.menuRenderer.BeginManualMenu("Delete world");

	if (programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].size()
		&& programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].back() == "Delete world"
		)
	{

		if (selected.size())
		{
			drawBackground();

			programData.ui.menuRenderer.Text("Are you sure you want to delete:", Colors_White);
			programData.ui.menuRenderer.Text(selected.c_str(), Colors_White);


			if (programData.ui.menuRenderer.Button("Delete", Colors_Gray, programData.ui.buttonTexture))
			{
				std::string deletePath = RESOURCES_PATH "worlds/";
				deletePath += selected;

				std::error_code error;
				std::filesystem::remove_all(deletePath, error);

				selected = {};

				programData.ui.menuRenderer.ExitCurrentMenu();
			}

			if (programData.ui.menuRenderer.Button("Cancle", Colors_Gray, programData.ui.buttonTexture))
			{
				programData.ui.menuRenderer.ExitCurrentMenu();
			}
		}
		else
		{
			programData.ui.menuRenderer.ExitCurrentMenu();
		}

		
	}

	programData.ui.menuRenderer.EndMenu();



	programData.ui.menuRenderer.BeginManualMenu("Create world");

	
	if (programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].size()
		&& programData.ui.menuRenderer.internal.allMenuStacks
		[programData.ui.menuRenderer.internal.currentId].back() == "Create world"
		)
	{

		programData.ui.menuRenderer.temporalViewPort
			= glm::vec4(0, 0, programData.ui.renderer2d.windowW / 2.6f, programData.ui.renderer2d.windowH);

		programData.ui.menuRenderer.Text("Create a new world!", Colors_White);
		

		drawBackground();

		programData.ui.menuRenderer.InputText("Name:", name, sizeof(name),
			Colors_Gray, programData.ui.buttonTexture);

		programData.ui.menuRenderer.InputText("Seed:", seed, sizeof(seed),
			Colors_Gray, programData.ui.buttonTexture);
		
		//programData.ui.menuRenderer.Toggle("Super Flat", Colors_Gray, &superFlatWorld, programData.ui.buttonTexture, programData.ui.buttonTexture);

		std::string finalName = RESOURCES_PATH "worlds/";
		finalName += name;

		if (name[0] == '\0')
		{
			programData.ui.menuRenderer.Button("Please enter a name!", {0.6,0.4,0.4,1},
				programData.ui.buttonTexture);
		}
		else if (std::filesystem::exists(finalName))
		{
			programData.ui.menuRenderer.Button("Name already exists!", {0.6,0.4,0.4,1},
				programData.ui.buttonTexture);
		}
		else
		{
			bool create = 0;
			bool createAndPlay = 0;


			if (programData.ui.menuRenderer.Button("Create!", Colors_Gray,
				programData.ui.buttonTexture))
			{
				create = true;
			}

			if (programData.ui.menuRenderer.Button("Create and play", Colors_Gray,
				programData.ui.buttonTexture))
			{
				createAndPlay = true;
			}

			if (create || createAndPlay)
			{
				std::error_code err;
				bool err2 = 0;
				std::filesystem::create_directory(finalName, err);


				{
					std::ifstream f(RESOURCES_PATH "gameData/worldGenerator/default.wgenerator");
					if (f.is_open())
					{
						std::stringstream buffer;
						buffer << f.rdbuf();
						if (!settings.loadSettings(buffer.str().c_str()))
						{
							err2 = true;
						}
					}

				}

				if (!err && !err2)
				{
					int finalSeed = 0;
					{
						//std::ofstream f(finalName + "/seed.txt");

						long long computedSeed = 0;
						long long pow = 1;
						for (int i = sizeof(seed) - 1; i >= 0; i--)
						{
							if (seed[i] != 0)
							{
								computedSeed += (seed[i] - '0') * pow;
								pow *= 10;
							}
						}

						if (computedSeed == 0)
						{
							computedSeed = time(0);
						}

						finalSeed = computedSeed;
						if (finalSeed < 0) { finalSeed = -finalSeed; }
						if (finalSeed == 0) { finalSeed = 1; }

						//f << (int)finalSeed;
						//f.close();
					};

					{
						std::ofstream f(finalName + "/worldGenSettings.wgenerator");
						settings.seed = finalSeed;
						settings.isSuperFlat = (currentIndex == 1);
						settings.isDebugGrass = (currentIndex == 2);

						settings.sanitize();
						f << settings.saveSettings();

					}

					if (createAndPlay)
					{
						hostServer(name);
					}
				}

				programData.ui.menuRenderer.ExitCurrentMenu();
			}

		}
		
		
		//programData.ui.menuRenderer.newColum(11);
		//programData.ui.menuRenderer.newColum(12);

		{
			auto &renderer = programData.ui.renderer2d;
			glui::Frame f({0,0, renderer.windowW, renderer.windowH});

			{
				glui::Frame f(glui::Box().xLeftPerc(0.35).yTopPerc(0.1).yDimensionPercentage(0.8).xDimensionPercentage(0.6)());

				{
					auto fullBox = glui::Box().xLeft().yTop().xDimensionPercentage(1.f).yDimensionPercentage(1.f)();
					

					auto buttonBox = glui::Box().xLeft().yBottom().xDimensionPercentage(1.f).yDimensionPixels(150.f)();
					glui::toggleOptions(renderer, buttonBox, "World type: ", Colors_White,
						"Normal|Super Flat|Debug grass", &currentIndex, true, programData.ui.font,
						programData.ui.buttonTexture, Colors_Gray, crt::mouseOnPicture(),
						platform::isLMouseHeld(), platform::isLMouseReleased());

					auto mapBox = glui::Box().xLeft().yTop().xDimensionPercentage(1.f).yDimensionPercentage(1.f)();
					mapBox.w -= buttonBox.w;

					if (mapBox.w > 0)
					{
						renderer.render9Patch(mapBox, 20,
							Colors_Gray, {}, 0.f, programData.ui.buttonTexture, 
							GL2D_DefaultTextureCoords, {0.2,0.8,0.8,0.2});

						//auto textureBox = mapBox;
						//textureBox = shrinkPercentage(textureBox, {0.6f, 0.6f});
						//
						//worldPreviewTexture.cleanup();
						//wg.applySettings(settings);
						//	
						//wg.generateChunkPreview(worldPreviewTexture, {textureBox.z,textureBox.w}, {});
						//
						//renderer.renderRectangle(textureBox, worldPreviewTexture);

					}

				}


			}


		}


	}
	else
	{
		memset(seed, 0, sizeof(seed));
		memset(name, 0, sizeof(name));
		currentIndex = 0;
		settings = {};
	}
	
	programData.ui.menuRenderer.EndMenu();


}

void ShadingSettings::normalize()
{

	viewDistance = glm::clamp(viewDistance, 1, 50);
	tonemapper = glm::clamp(tonemapper, 0, 4);
	shadows = glm::clamp(shadows, 0, 2);
	waterType = glm::clamp(waterType, 0, 1);

	waterColor = glm::clamp(waterColor, glm::vec3(0.f), glm::vec3(2.f, 2.f, 2.f));
	underWaterColor = glm::clamp(underWaterColor, glm::vec3(0.f), glm::vec3(2.f, 2.f, 2.f));

	underwaterDarkenStrength = glm::clamp(underwaterDarkenStrength, 0.f, 1.f);
	underwaterDarkenDistance = glm::clamp(underwaterDarkenDistance, 0.f, 40.f);
	fogGradientUnderWater = glm::clamp(fogGradientUnderWater, 0.f, 32.f);
	workerThreadsForBaking = glm::clamp(workerThreadsForBaking, 0, 10);
	asyncChunkBaking = glm::clamp(asyncChunkBaking, 0, 1);
	greedyMeshing = glm::clamp(greedyMeshing, 0, 1);
	lodStrength = glm::clamp(lodStrength, 0, 5);

	bloomTresshold = glm::clamp(bloomTresshold, 0.1f, 1.f);
	bloomMultiplier = glm::clamp(bloomMultiplier, 0.0f, 1.f);
	
	PBR = glm::clamp(PBR, 0, 1);
	bloom = glm::clamp(bloom, 0, 1);
	SSR = glm::clamp(SSR, 0, 1);
	halfSizeReflections = glm::clamp(halfSizeReflections, 0, 1);
	hizReflections = glm::clamp(hizReflections, 0, 1);
	useLights = glm::clamp(useLights, 0, 1);
	lightsStrength = glm::clamp(lightsStrength, 0.1f, 2.f);

	maxLights = glm::clamp(maxLights, 1,100);

	exposure = glm::clamp(exposure, -2.f, 2.f);
	fogGradient = glm::clamp(fogGradient, 0.f, 100.f);
	horizonFog = glm::clamp(horizonFog, 0.f, 1.f);
	sunlitLeaves = glm::clamp(sunlitLeaves, 0.f, 1.f);


	toneMapSaturation = glm::clamp(toneMapSaturation, 0.f, 2.f);
	toneMapVibrance = glm::clamp(toneMapVibrance, 0.f, 2.f);
	toneMapGamma = glm::clamp(toneMapGamma, 0.1f, 2.f);
	toneMapShadowBoost = glm::clamp(toneMapShadowBoost, -1.f, 1.f);
	toneMapHighlightBoost = glm::clamp(toneMapHighlightBoost, -1.f, 1.f);
	vignette = glm::clamp(vignette, 0.f, 1.f);
	colorCorrection = glm::clamp(colorCorrection, 0, 1);
	ccExposure = glm::clamp(ccExposure, glm::vec3(0.f), glm::vec3(10.f));
	ccBrightness = glm::clamp(ccBrightness, glm::vec3(-1.f), glm::vec3(1.f));
	ccContrast = glm::clamp(ccContrast, glm::vec3(0.f), glm::vec3(5.f));
	ccMidpoint = glm::clamp(ccMidpoint, glm::vec3(0.f), glm::vec3(1.f));
	ccTemperature = glm::clamp(ccTemperature, -1.f, 1.f);
	ccTint = glm::clamp(ccTint, -1.f, 1.f);
	gradeWarmth = glm::clamp(gradeWarmth, -1.f, 1.f);
	gradeTint = glm::clamp(gradeTint, -1.f, 1.f);
	gradeContrast = glm::clamp(gradeContrast, glm::vec3(-1.f), glm::vec3(1.f));
	gradeToe = glm::clamp(gradeToe, glm::vec3(-1.f), glm::vec3(1.f));
	gradeShoulder = glm::clamp(gradeShoulder, glm::vec3(-1.f), glm::vec3(1.f));
	gradeShadows = glm::clamp(gradeShadows, glm::vec3(-0.2f), glm::vec3(0.2f));
	gradeMidtones = glm::clamp(gradeMidtones, glm::vec3(-1.f), glm::vec3(1.f));
	gradeHighlights = glm::clamp(gradeHighlights, glm::vec3(-0.5f), glm::vec3(0.5f));
	gradeShadowAmount = glm::clamp(gradeShadowAmount, 0.f, 1.f);
	gradeMidtoneAmount = glm::clamp(gradeMidtoneAmount, 0.f, 1.f);
	gradeHighlightAmount = glm::clamp(gradeHighlightAmount, 0.f, 1.f);
	gradeSaturation = glm::clamp(gradeSaturation, 0.f, 2.f);
	gradeColorBoost = glm::clamp(gradeColorBoost, -1.f, 1.f);
	for (int i = 0; i < 3; i++)
	{
		gradePopColor[i] = glm::clamp(gradePopColor[i], glm::vec3(0.f), glm::vec3(1.f));
		gradePopAmount[i] = glm::clamp(gradePopAmount[i], 0.f, 1.f);
		gradePopWidth[i] = glm::clamp(gradePopWidth[i], 10.f, 180.f);
	}
	gradeDensity = glm::clamp(gradeDensity, 0.f, 1.f);
	gradeThroughHaze = gradeThroughHaze ? 1 : 0;
	nightGrade = nightGrade ? 1 : 0;
	nightSaturation = glm::clamp(nightSaturation, 0.f, 2.f);
	nightVibrance = glm::clamp(nightVibrance, 0.f, 1.f);
	nightGamma = glm::clamp(nightGamma, 0.f, 1.f);
	nightWarmth = glm::clamp(nightWarmth, -1.f, 1.f);
	nightExposure = glm::clamp(nightExposure, 0.25f, 4.f);
	skyGlowOnWorld = skyGlowOnWorld ? 1 : 0;
	gradePrintFilm = glm::clamp(gradePrintFilm, 0.f, 1.f);
	gradeHalation = glm::clamp(gradeHalation, 0.f, 1.f);
	gradeHalationSize = glm::clamp(gradeHalationSize, 2.f, 40.f);
	gradeHalationThreshold = glm::clamp(gradeHalationThreshold, 0.1f, 4.f);
	for (int i = 0; i < 8; i++)
	{
		gradeHueShift[i] = glm::clamp(gradeHueShift[i], -60.f, 60.f);
		gradeHueSat[i] = glm::clamp(gradeHueSat[i], 0.f, 2.f);
		gradeHueLum[i] = glm::clamp(gradeHueLum[i], -1.f, 1.f);
	}
	gradeShadowColor = glm::clamp(gradeShadowColor, glm::vec3(0.f), glm::vec3(1.f));
	gradeMidtoneColor = glm::clamp(gradeMidtoneColor, glm::vec3(0.f), glm::vec3(1.f));
	gradeHighlightColor = glm::clamp(gradeHighlightColor, glm::vec3(0.f), glm::vec3(1.f));
	ccFilter = glm::clamp(ccFilter, glm::vec3(0.f), glm::vec3(1.f));
	ccFilterIntensity = glm::clamp(ccFilterIntensity, 0.f, 10.f);
	sharpenNear = glm::clamp(sharpenNear, 0.f, 2.f);
	sharpenFar = glm::clamp(sharpenFar, 0.f, 2.f);
	sharpenNearDistance = glm::clamp(sharpenNearDistance, 0.f, 512.f);
	sharpenFarDistance = glm::clamp(sharpenFarDistance, sharpenNearDistance, 512.f);
	chromaticAberration = glm::clamp(chromaticAberration, 0.f, 1.f);
	filmGrain = glm::clamp(filmGrain, 0.f, 1.f);
	grainShadows = glm::clamp(grainShadows, 0.f, 2.f);
	grainMidtones = glm::clamp(grainMidtones, 0.f, 2.f);
	grainHighlights = glm::clamp(grainHighlights, 0.f, 2.f);
	grainSize = glm::clamp(grainSize, 1.f, 4.f);
	crt = glm::clamp(crt, 0, 1);
	crtIntensity = glm::clamp(crtIntensity, 1, 100);
	screenEffects = glm::clamp(screenEffects, 0, 1);
	psxLook = glm::clamp(psxLook, 0, 2);
	psxAverage = glm::clamp(psxAverage, 0, 1);
	taa = glm::clamp(taa, 0, 1);
	depthOfField = glm::clamp(depthOfField, 0, 1);
	debugMenus = glm::clamp(debugMenus, 0, 1);
	grassBlades = glm::clamp(grassBlades, 0, 1);
	grassDetail = glm::clamp(grassDetail, 0, 3);
	grassReach = glm::clamp(grassReach, 0, 3);
	grassShadows = glm::clamp(grassShadows, 0, 1);
	grassSway = glm::clamp(grassSway, 0, 1);
	grassFlowers = glm::clamp(grassFlowers, 0, 1);
	grassFarCards = glm::clamp(grassFarCards, 0, 1);
	grassSunGlow = glm::clamp(grassSunGlow, 0, 1);
	grassBands = glm::clamp(grassBands, 0, 1);
	grassSteadyBlades = glm::clamp(grassSteadyBlades, 0, 1);
	grassFarPaint = glm::clamp(grassFarPaint, 0, 1);
	grassTurf = glm::clamp(grassTurf, 0, 1);
	grassTurfThin = glm::clamp(grassTurfThin, 0, 1);
	grassFarTurfWalk = glm::clamp(grassFarTurfWalk, 0, 2);
	grassFarCardThick = glm::clamp(grassFarCardThick, 0, 1);
	grassFarCardColour = glm::clamp(grassFarCardColour, 0, 1);
	grassGroundFade = glm::clamp(grassGroundFade, 0, 1);
	grassStyle = glm::clamp(grassStyle, 0, 2);
	vsync = glm::clamp(vsync, 0, 1);
	fullScreen = glm::clamp(fullScreen, 0, 1);
	frameCap = glm::clamp(frameCap, 0, 2);
	renderScale = glm::clamp(renderScale, 0, 2);
	glm::vec3 toneMapLift = glm::clamp(toneMapLift ,glm::vec3(0.f), glm::vec3(1));
	glm::vec3 toneMapGain = glm::clamp(toneMapGain, glm::vec3(0.f), glm::vec3(1));

}
