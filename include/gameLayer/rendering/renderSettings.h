#pragma once

#include "glui/glui.h"
#include <filesystem>

struct ProgramData;


void displayWorldSelectorMenuButton(ProgramData &programData);

void displayWorldSelectorMenu(ProgramData &programData);

void displayRenderSettingsMenuButton(ProgramData &programData);
void displayRenderSettingsMenu(ProgramData &programData);

void displaySettingsMenuButton(ProgramData &programData);
void displaySettingsMenu(ProgramData &programData);

bool shouldReloadTexturePacks();

std::vector<std::filesystem::path> getUsedTexturePacksAndResetFlag();

// Reads which texture packs were in use last time (playerSettings/texturePacks.txt).
void loadTexturePackChoice();

void displayTexturePacksSettingsMenuButton(ProgramData &programData);

void displayTexturePacksSettingsMenu(ProgramData &programData);

void displaySkinSelectorMenu(ProgramData &programData);

void displaySkinSelectorMenuButton(ProgramData &programData);

void displayVolumeMenu(ProgramData &programData);

void displayVolumeMenuButton(ProgramData &programData);


std::string getSkinName();

struct ShadingSettings
{

	int viewDistance = 50;
	int tonemapper = 0;
	int shadows = 0;
	int waterType = 1;
	int workerThreadsForBaking = 2; //MOVE TODO
	int lodStrength = 1; //MOVE TODO
	int PBR = 1;
	int maxLights = 40;
	int useLights = 1;
	float lightsStrength = 1.f;
	bool FXAA = 1;

	glm::vec3 waterColor = (glm::vec3(6, 42, 52) / 255.f);
	glm::vec3 underWaterColor = glm::vec3(0, 17, 25) / 255.f;

	float underwaterDarkenStrength = 0.94;
	float underwaterDarkenDistance = 29;
	float fogGradientUnderWater = 1.9;
	
	float bloomTresshold = 0.5;
	float bloomMultiplier = 0.5;

	float exposure = 0;
	float fogGradient = 16.f;
	// The horizon fog: how thick, 0 (only the world's edge fades into the
	// sky) to 1 (the fog starts close by).
	float horizonFog = 0.4f;
	int bloom = 1;

	int SSR = 1;

	float toneMapSaturation = 1;
	float toneMapVibrance = 1;
	float toneMapGamma = 1;
	float toneMapShadowBoost = 0;
	float toneMapHighlightBoost = 0;
	float vignette = 0.15;

	// The CRT filter (rendering/crt.h): on/off, and how strong, 1..100.
	int crt = 1;
	int crtIntensity = 50;

	// Milestone G2's screen effects (rendering/postModifiers.h): the flash on
	// a hit, the low health and poison looks, the splash. Off for anyone who
	// would rather not have flashes.
	int screenEffects = 1;

	// The PSX look (wgpuWorld's Lighting::psx): 0 off, 1 while it snows, 2
	// always.
	int psxLook = 1;

	// The ImGui debug windows (client controll, Profiler, Server window): 0
	// hidden, 1 shown. F9 flips it in game (fn+F9 on a Mac).
	int debugMenus = 0;

	// Grass blades near the camera instead of flat grass (chunkFaces.wgsl's
	// vs_blade): 0 off, 1 on.
	int grassBlades = 1;
	// How much of the near grass bush is kept farther out: 0 low, 1
	// medium, 2 high, 3 ultra (wgpuWorld's grassDetailKeepFar: the share of
	// its cards kept in the far band).
	int grassDetail = 1;

	glm::vec3 toneMapLift = glm::vec3(0.5);
	glm::vec3 toneMapGain = glm::vec3(0.5);

	void normalize();

	// Equality operator
	bool operator==(const ShadingSettings &other) const
	{
		return std::memcmp(this, &other, sizeof(ShadingSettings)) == 0;
	}

	// Inequality operator
	bool operator!=(const ShadingSettings &other) const
	{
		return !(*this == other);
	}
};

ShadingSettings &getShadingSettings();

// The settings in effect, which are the player's unless a test run holds
// them: OURCRAFT_VIEW_DISTANCE and OURCRAFT_LOD_STRENGTH for the whole run,
// else the grass bench's preset while the bench is on (settingOverrides).
// The overrides never touch the player's settings file.
struct SettingOverrides
{
	int viewDistance = -1; // -1: the player's
	int lodStrength = -1;
	int grassDetail = -1;
};
SettingOverrides &settingOverrides();
int viewDistanceInEffect();
int lodStrengthInEffect();
int grassDetailInEffect();

bool checkIfShadingSettingsChangedForShaderReloads();

void saveShadingSettings();

void loadShadingSettings();