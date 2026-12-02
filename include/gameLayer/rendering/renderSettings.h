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
	// Optimization roadmap O1: 1 bakes chunks on the worker threads while
	// frames go on (a chunk's new faces show a frame or more later; your own
	// block edits still bake in the frame), 0 bakes them as before, the frame
	// waiting for every bake it starts. Needs at least one worker thread
	// (workerThreadsForBaking); with none it bakes as before.
	int asyncChunkBaking = 1;
	// Optimization roadmap O2: 1 merges a chunk's matching block faces into
	// rectangles when it is built (fewer faces to draw), 0 builds one face
	// per block side, as before. Never while the PSX look is on.
	int greedyMeshing = 1;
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
	// The plain sky's glow over the world (2026-11-26): 0 (the default) the
	// sky is kept out of the bloom, so its blue haze no longer washes over
	// the trees and hills in front of it and their colors stay clear (the
	// sky keeps its own glow); 1 as before, the whole sky glowing over
	// everything.
	int skyGlowOnWorld = 0;

	float exposure = 0;
	float fogGradient = 16.f;
	// The horizon fog: how thick, 0 (only the world's edge fades into the
	// sky) to 1 (the fog starts close by).
	float horizonFog = 0.4f;
	// Sunlit leaves (2026-11-26): how much a leaf block's sides catch the
	// sun, as a canopy of leaves facing every way does, 0 (as a stone
	// block's: at noon only the tops) to 1. Without it, trees' sides are in
	// shade all through the middle of the day.
	float sunlitLeaves = 0.6f;
	int bloom = 1;

	int SSR = 1;
	// O17: the water's, glass's and ice's reflections at half size (about a
	// quarter of the work; a little softer). 0 brings back each pixel's own.
	int halfSizeReflections = 1;
	// O17 (2026-12-01): the half-size reflections' rays march a depth
	// pyramid (1, Hi-Z); 0 brings back the steps.
	int hizReflections = 1;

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
	// The PSX look's cells (GrassTechniques::psxAverage): 1 each shows the
	// average of the screen pixels under it, 0 the one pixel in its middle
	// (sharper, but anything thinner than a cell, far grass and flowers,
	// shimmers as the camera moves). On by default (2026-11-25).
	int psxAverage = 1;
	// Temporal anti-aliasing (GrassTechniques::taa): 1 each pixel blended
	// with the frames before it, from a camera moved by a fraction of a
	// pixel each frame, so what is thinner than a pixel (far grass, far
	// flowers) stops shimmering; 0 off. Not with the PSX look, whose cells
	// are averaged instead. On by default (2026-11-25).
	int taa = 1;
	// Depth of field (GrassTechniques::dof): 1 the camera focuses on what
	// the crosshair points at (never past 32 blocks, so the far grass stays
	// soft) and only what is well past that softens; 0 off. The hand and
	// held item are never blurred. On by default (2026-11-25).
	int depthOfField = 1;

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
	// Roadmap F3: how far from the camera the grass is drawn as the bush
	// and blades (Renderer::grassRadius): 0 24 blocks, 1 32, 2 40, 3 48.
	// The far cards' end and the bush's hand-off are shares of it. 32 holds
	// 75 fps at view 50 at 1920x1080 and looks like 48 from the ground.
	int grassReach = 1;
	// Roadmap F4: the grass in the sun's shadow maps (wgpuWorld's
	// GrassTechniques::grassShadows): 0 off, 1 on. Only with shadows on.
	// Off by default and best left off (2026-11-23): on, the swaying grass
	// in the shadow maps makes the far grass flicker; the menu warns.
	int grassShadows = 0;
	// Roadmap F6: the wind moving the grass (GrassTechniques::sway): 0 still,
	// 1 swaying.
	int grassSway = 1;
	// What the near grass is made of: 0 the low-poly mesh clump (roadmap M0,
	// GrassTechniques::lowPolyClump, drawn by the bush's path), 1 curved
	// blades (G3, GrassTechniques::curvedBlades, drawn in every band in place
	// of the bush, with M1's colours and M2's shapes), 2 the card bush.
	// Curved blades are the default, as the newest work (the user wants to
	// open the game on whatever is being worked on); saved as grassStyleV2
	// so an older saved value doesn't hold it back.
	int grassStyle = 1;
	// Roadmap M6: flowers and seed heads among the grass
	// (GrassTechniques::flowers): 0 off, 1 on. On by default, as the newest
	// grass work.
	int grassFlowers = 1;
	// Roadmap M7: the far grass cards (GrassTechniques::bladeCards): 1
	// pictured from the curved blades, 0 the old tall-grass sprite cards.
	// On by default, as the newest grass work. Only with curved blades.
	int grassFarCards = 1;
	// Roadmap M3: the sun through the curved blades and their sheen
	// (GrassTechniques::bladeLight): 0 off, 1 on. On by default, as the
	// grass work it came with. Only with curved blades.
	int grassSunGlow = 1;
	// Roadmap M8: the grass in bands (GrassTechniques::bands): 1 curved
	// blades near and the far cards beyond (a tuft's blades give way to
	// them from 24 to 29.5 blocks), 0 blades for every tuft out to near the
	// reach's end. On by default, as the newest grass work. Only with
	// curved blades.
	int grassBands = 1;
	// The curved blades' count (GrassTechniques::steadyBlades): 1 steady,
	// a cell's blades the same at every distance, so none grows in as the
	// player walks up; 0 fewer with distance (faster). On by default, as the
	// newest grass work (2026-11-24). Only with curved blades.
	int grassSteadyBlades = 1;
	// Past the blades, the grass painted on the ground out to the view
	// distance (GrassTechniques::farPaint): 1 on, 0 the grass tops' bare
	// picture. On by default, as the newest grass work (2026-11-24). Only
	// with curved blades.
	int grassFarPaint = 1;
	// The turf (GrassTechniques::turf): past the blades, shells on the grass
	// tops as tall as the blades, out to the horizon, in place of the far
	// cards and the paint: 1 on, 0 off. On by default, as the newest grass
	// work (2026-11-24). Only with curved blades.
	int grassTurf = 1;
	// The far turf on fewer layers (GrassTechniques::turfThin): 1 on (four
	// layers near, two past 48 blocks, one past 96), 0 four everywhere. On
	// by default, as the newest grass work (2026-11-30).
	int grassTurfThin = 1;
	// The far turf's walk (GrassTechniques::farTurfSteps): the most strands
	// a layer looks at in a chunk past 48 blocks, 0 six (as before), 1
	// three, 2 two (2026-12-01, roadmap O16). Nearer turf keeps six. Two
	// by default: the user saw no difference from six, and it is the fastest.
	int grassFarTurfWalk = 2;
	// The far cards' pictures (GrassTechniques::farCardThick, 2026-12-01):
	// 0 the old ones (16 blades a tuft), 1 the thick ones (32), so a far
	// clump is as full as the blades near it. Thick by default.
	int grassFarCardThick = 1;
	// The far cards' colour (GrassTechniques::farCardMatched, 2026-12-01):
	// 0 the picture's own (OLD), 1 matched to the curved blades' at the
	// same distance, a factor for each of green, dry and snowy grass
	// (grass.wgsl's bladeCardColour). Matched by default.
	int grassFarCardColour = 1;
	// The ground under the grass seen from above (GrassTechniques::groundFade,
	// 2026-12-01): 0 darkened from every height (DARK, as before), 1 its
	// shade and roots' colour fading out from 3 to 12 blocks above it, so
	// from up high the blades' area is no dark circle round the player.
	// Faded by default.
	int grassGroundFade = 1;
	// Roadmap F5: vsync 1 on (no tearing, the frame rate in steps of the
	// refresh), 0 off; with it off, a frame cap: 0 none, 1 the display's
	// refresh rate, 2 60.
	int vsync = 1;
	int frameCap = 0;
	// Full screen (2026-11-30): 1 the game opens in its own full screen (a
	// borderless window the monitor's size, F11's), 0 in a window. F11
	// flips it and it is saved, so the game opens the way it was left.
	int fullScreen = 1;
	// Roadmap F2: the world drawn at 0 100%, 1 75% or 2 50% of the
	// screen's size (renderScaleShare), stretched onto it; the HUD and
	// menus stay at full size.
	int renderScale = 0;

	glm::vec3 toneMapLift = glm::vec3(0.5);
	glm::vec3 toneMapGain = glm::vec3(0.5);

	// Color correction (rendering/colorCorrection.h, after AcerolaFX's Color
	// Correct), on the HDR picture before the tone mapper; every value below
	// at its default changes nothing. F6 opens its panel in game.
	int colorCorrection = 1;           // 0 bypassed (the panel's A/B switch)
	// Exposure, brightness, contrast and its midpoint have a value for each
	// of red, green and blue (2026-11-25; the panel links them by default,
	// so the simple case is one slider). Saved as ccExposureRGB etc.; an old
	// save's single value loads into all three.
	glm::vec3 ccExposure = glm::vec3(1);      // multiplies the picture
	glm::vec3 ccBrightness = glm::vec3(0);    // added to it
	glm::vec3 ccContrast = glm::vec3(1);      // the slope about ccMidpoint
	glm::vec3 ccMidpoint = glm::vec3(0.18f);  // the linear value contrast pivots on (mid grey)
	float ccTemperature = 0;           // white balance: -1 cooler .. 1 warmer
	float ccTint = 0;                  // white balance: -1 greener .. 1 more magenta
	glm::vec3 ccFilter = glm::vec3(1); // multiplies the picture (white: none)
	float ccFilterIntensity = 1;       // how strongly, HDR (past 1 brightens)
	// After AcerolaFX's other passes: contrast-adaptive sharpening (CAS),
	// chromatic aberration (0..1) and film grain (0..1). The sharpening
	// goes by distance (2026-11-25): sharpenNear up to sharpenNearDistance
	// blocks from the camera, fading smoothly to sharpenFar at
	// sharpenFarDistance and beyond (the sky too). 0..2 each (past 1 CAS's
	// strongest, pushed further). Saved under these names; the old single
	// `sharpen` is not read, so its 0 doesn't hide the new default.
	float sharpenNear = 0.6f;
	float sharpenFar = 0;
	float sharpenNearDistance = 8;
	float sharpenFarDistance = 40;
	float chromaticAberration = 0;
	float filmGrain = 0;
	// The grain by tone (2026-11-25): how much of it the shadows, midtones
	// and highlights take (0..2 each; each range's weight peaks at 1, at
	// display brightness 0.25, 0.5 and 0.75, and none on pure black or
	// white), and the specks' size in pixels. The defaults are the grain as
	// it was: midtones only, 1.5 pixels.
	float grainShadows = 0;
	float grainMidtones = 1;
	float grainHighlights = 0;
	float grainSize = 1.5f;

	// The look (colorCorrection.h's grade): what the F6 panel's presets set,
	// mostly on the display picture after the tone mapper (post.wgsl's
	// gradeLook). Every value at its default changes nothing.
	int gradePreset = 0;                 // the preset last chosen (colorCorrection::presetName)
	float gradeWarmth = 0;               // added to ccTemperature (before the tone mapper)
	float gradeTint = 0;                 // added to ccTint
	// These six have a value for each of red, green and blue (2026-11-25;
	// linked in the panel by default, the presets set all three alike).
	// Saved as gradeContrastRGB etc.; an old save's single value loads into all three.
	glm::vec3 gradeContrast = glm::vec3(0);   // an S-curve, -1..1: toe and shoulder together
	glm::vec3 gradeToe = glm::vec3(0);        // the shadows' curve, -1 lifted .. 1 deeper
	glm::vec3 gradeShoulder = glm::vec3(0);   // the highlights' curve, -1 softer .. 1 brighter
	glm::vec3 gradeShadows = glm::vec3(0);    // lift: raises (or lowers) black, -0.2..0.2
	glm::vec3 gradeMidtones = glm::vec3(0);   // gamma: brightens (or darkens) the mid tones, -1..1
	glm::vec3 gradeHighlights = glm::vec3(0); // gain: scales white, -0.5..0.5
	glm::vec3 gradeShadowColor = glm::vec3(0.2f, 0.45f, 0.8f);    // only its hue counts
	glm::vec3 gradeMidtoneColor = glm::vec3(0.85f, 0.65f, 0.4f);
	glm::vec3 gradeHighlightColor = glm::vec3(1.f, 0.7f, 0.35f);
	float gradeShadowAmount = 0;         // how much the shadows take that hue, 0..1
	float gradeMidtoneAmount = 0;
	float gradeHighlightAmount = 0;
	float gradeSaturation = 1;           // 0 grey .. 2
	// Color boost and the pop colors (2026-11-25, the presets set them
	// too): color boost -1..1 changes the saturation of the dull colors and
	// leaves the vivid ones (Resolve's Color Boost); each of three pop
	// colors' hue (only its hue counts) is made more saturated by its
	// amount (0..1: up to three times), over its width in degrees of hue,
	// the rest alone (one point of Resolve's Hue vs Sat curve each). The
	// first is saved under the names it had when there was one
	// (gradePopColor, gradePopAmount, gradePopWidth), the others as
	// gradePop2Color and so on.
	float gradeColorBoost = 0;
	glm::vec3 gradePopColor[3] = {glm::vec3(1.f, 0.25f, 0.15f), glm::vec3(0.2f, 0.5f, 1.f), glm::vec3(0.6f, 0.3f, 1.f)};
	float gradePopAmount[3] = {0, 0, 0};
	float gradePopWidth[3] = {50, 50, 50}; // degrees of hue, 10..180
	// Density (2026-11-25, the presets set it too): colors darkened by how
	// saturated they are, as on film stock; greys and white stay, a pure
	// color loses up to half its brightness at 1. 0..1.
	float gradeDensity = 0;
	// Film (2026-11-25, the presets set them too): the print film curve
	// (0..1: print stock's S-curve per dye layer, more contrast, cyan-blue
	// shadows, warm highlights), halation (0..1: a red-orange fringe
	// outside what is brighter than white) and halation's reach in pixels
	// at 1080 lines (2..40), and the exposed light it starts from
	// (0.1..4; 1 is white before the tone mapper).
	float gradePrintFilm = 0;
	float gradeHalation = 0;
	float gradeHalationSize = 10;
	float gradeHalationThreshold = 0.3f;
	// The hue curves (2026-11-25; the presets set them flat): a value at
	// each of eight hues (colorCorrection::hueCurveHues: red, orange,
	// yellow, green, cyan, blue, purple, magenta), a smooth curve through
	// them around the color wheel. Hue vs hue turns those colors' hue
	// (degrees, -60..60), hue vs saturation multiplies their saturation
	// (0..2), hue vs brightness changes their brightness (-1 half .. 1
	// twice, by how colorful the pixel is). Flat (0, 1, 0) changes nothing.
	float gradeHueShift[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	float gradeHueSat[8] = {1, 1, 1, 1, 1, 1, 1, 1};
	float gradeHueLum[8] = {0, 0, 0, 0, 0, 0, 0, 0};
	// See through haze (2026-11-26): the pop colors and hue curves read each
	// pixel's color as it is without the distance haze (the fog toward the
	// sky), and change it under the haze, so a far red tree pops as a near
	// one does. 0 off: they read the hazed color, as before. (An int, not a
	// bool: the settings compare by their bytes.)
	int gradeThroughHaze = 1;

	// The night grade (2026-11-26): changes to the grade above that fade in
	// with the night sky (colorCorrection::applyNightGrade), so a grade
	// made at noon holds up after dark. Each is a change to the day's
	// value, so changing the day grade carries into the night. At the
	// values in parentheses it changes nothing.
	int nightGrade = 1;               // 1 on, 0 off
	float nightSaturation = 0.85f;    // multiplies Look saturation, 0..2 (1)
	float nightVibrance = 0.4f;       // how much of Vibrance's boost stays, 0..1 (1)
	float nightGamma = 0.5f;          // how much of Gamma's darkening of the darks stays, 0..1 (1)
	float nightWarmth = -0.08f;       // added to the warmth, -1..1 (0)
	float nightExposure = 1.f;        // multiplies the exposure, 0.25..4 (1)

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
// O1: whether chunks bake alongside the frames (the setting, or
// OURCRAFT_ASYNC_BAKE=0|1).
bool asyncChunkBakingInEffect();
// O2: whether chunks merge their faces (the setting, or
// OURCRAFT_GREEDY=0|1). The PSX look turns it off on its own (Renderer).
bool greedyMeshingSettingInEffect();
int grassDetailInEffect();
// Roadmap F3: the player's grass reach, in blocks (24, 32, 40 or 48).
float grassReachBlocks();
// Roadmap F2: the player's render scale as a share (1, 0.75 or 0.5).
float renderScaleShare();

bool checkIfShadingSettingsChangedForShaderReloads();

void saveShadingSettings();

void loadShadingSettings();

// Saved settings (2026-11-26): every file in playerSettings/ (render,
// grading, grass, sound, texture packs) copied as a set into
// playerSettings/saved/<name>/, and copied back and reloaded on a load. The
// Settings menu's "Saved settings" and the chat's /settings use these. Each
// returns a line to show the player.
std::vector<std::string> savedSettingsNames();
std::string saveAllSettings(const std::string &name);
std::string loadAllSettings(ProgramData &programData, const std::string &name);
std::string deleteSavedSettings(const std::string &name);
// A chat line starting with /settings, /saveall or /loadall, handled on the
// client: true when it was one (its reply in `reply`).
bool handleSettingsChatCommand(ProgramData &programData, const std::string &line, std::string &reply);