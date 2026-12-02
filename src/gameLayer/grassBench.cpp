#include "grassBench.h"
#include "rendering/renderer.h"
#include "rendering/wgpuWorld.h"
#include "rendering/renderSettings.h"
#include "wgpuWindow.h"
#include "platformInput.h"
#include "gameplay/weather.h"
#include "multyPlayer/server.h"

#include <imgui.h>
#include <stb_image_write/stb_image_write.h>
#include <stb_truetype/stb_truetype.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace grassBench
{
namespace
{
	// The Far turf setting (GrassTechniques::turfThin), in play and in the
	// bench alike; OURCRAFT_TURF_THIN=0|1 holds it for test runs.
	bool turfThinSetting()
	{
		static const int fromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_TURF_THIN");
			return env ? std::atoi(env) : -1;
		}();
		return (fromEnvironment >= 0 ? fromEnvironment : getShadingSettings().grassTurfThin) != 0;
	}

	// The Far turf walk setting (GrassTechniques::farTurfSteps);
	// OURCRAFT_TURF_FAR_STEPS=6|3|2 (or any 1 to 6) holds it for test runs.
	int farTurfStepsSetting()
	{
		static const int fromEnvironment = []()
		{
			const char *env = std::getenv("OURCRAFT_TURF_FAR_STEPS");
			return env ? std::atoi(env) : -1;
		}();
		if (fromEnvironment > 0) { return std::min(fromEnvironment, 6); }
		const int steps[3] = { 6, 3, 2 };
		return steps[std::clamp(getShadingSettings().grassFarTurfWalk, 0, 2)];
	}

	// The Far card pictures and Far card colour settings
	// (GrassTechniques::farCardThick, farCardMatched); OURCRAFT_FAR_CARD_THICK
	// and OURCRAFT_FAR_CARD_COLOUR=0|1 hold them for test runs.
	int fromEnvironmentFlag(const char *name)
	{
		const char *env = std::getenv(name);
		return env ? (std::atoi(env) != 0) : -1;
	}

	bool farCardThickSetting()
	{
		static const int fromEnvironment = fromEnvironmentFlag("OURCRAFT_FAR_CARD_THICK");
		return (fromEnvironment >= 0 ? fromEnvironment : getShadingSettings().grassFarCardThick) != 0;
	}

	bool farCardMatchedSetting()
	{
		static const int fromEnvironment = fromEnvironmentFlag("OURCRAFT_FAR_CARD_COLOUR");
		return (fromEnvironment >= 0 ? fromEnvironment : getShadingSettings().grassFarCardColour) != 0;
	}

	// The Grass ground from above setting (GrassTechniques::groundFade);
	// OURCRAFT_GROUND_FADE=0|1 holds it for test runs.
	bool groundFadeSetting()
	{
		static const int fromEnvironment = fromEnvironmentFlag("OURCRAFT_GROUND_FADE");
		return (fromEnvironment >= 0 ? fromEnvironment : getShadingSettings().grassGroundFade) != 0;
	}

	// ---- Presets and bookmarks --------------------------------------------

	// Every grass switch the bench knows, by name. The renderer's own
	// (reach, density, clumps, shells) are copied onto it when a preset is
	// applied, and can be moved after; the rest the bench holds each frame.
	struct Preset
	{
		std::string name;
		int grass = 1;         // the grass drawn at all (the Grass setting held)
		// Roadmap G1: the techniques, each on its own (wgpuWorld's
		// GrassTechniques). Bands are bits: 1 near, 2 middle, 4 far.
		int bushBands = 7;     // the card bush
		int bladeBands = -1;   // the generated blades; -1 wherever the bush is not
		int groundTint = 1;    // the ground under grass in the roots' colour
		int rootFade = 1;      // the cards' feet in the roots' colour
		int groundShade = 1;   // the dithered shade under the blades
		int tuftJitter = 1;    // tufts off the block's middle and wider
		int farCards = 1;      // the chunks' tall-grass sprites, past the near techniques
		int farRecolour = 1;   // the far green sprites brought to the bush's colour
		int trimTufts = 1;     // roadmap P2: chunks past the far cards' end drawn without their tufts
		int wideCopies = 1;    // roadmap P5: a bare top's copies four, wider, far out (sixteen at 0)
		int grassShadows = 0;  // the grass in the sun's shadow maps (bush, blades, the chunks' tufts); off, as the game's default (it makes the far grass flicker)
		int sway = 1;          // roadmap F6: the wind's sums on the grass (0 skips them; the clock is held either way)
		int curved = 0;        // roadmap G3: the generated blades as curves, in clumps
		int clump = 0;         // roadmap M0: the bush's path draws the low-poly mesh clump, not the cards
		int bladeColour = 1;   // roadmap M1: the blades' colour root to tip, clump hues, dry blades
		int bladeShapes = 1;   // roadmap M2: the curved blades in kinds drawn in Blender
		int bladeLight = 1;    // roadmap M3: the sun through the curved blades, and their sheen
		int clumpShade = 1;    // roadmap M5: the ground's shade follows the clumps (0: the dither's checkerboard)
		int flowers = 1;       // roadmap M6: flowers and seed heads among the grass
		int bladeCards = 1;    // roadmap M7: the far cards pictured from the curved blades (0: the sprite cards)
		int bands = 1;         // roadmap M8: a tuft's curved blades give way to the far cards from bandFrom to bandTo blocks (0: all blades, to 0.62-0.95 of the reach)
		float bandFrom = 24.f;
		float bandTo = 29.5f;
		int steady = 1;        // a cell's curved blades the same at every distance (0: fewer far, seen growing in)
		int farPaint = 1;      // past the blades, the grass painted on the ground (0: the tops' bare picture)
		int turf = 1;          // past the blades, shells on the grass tops to the horizon (0: far cards, then paint)
		int psxAverage = 1;    // the PSX look's cells the average of the pixels under them (0: the middle pixel)
		int taa = 1;           // temporal anti-aliasing (0: off)
		int dof = 1;           // depth of field (0: off)
		float reach = 22;      // Renderer::grassRadius
		float density = 1;     // Renderer::grassDensity
		float clumps = 1;      // Renderer::grassClumps
		float wind = 0.35f;    // the wind, 0..1 (0.35 clear weather, 1 a storm)
		int still = 1;         // the animation's clock held: nothing sways
		int prepass = -1;      // the depth prepass: -1 as it is, 0 off, 1 on
		// The world's settings, held over the player's while the bench is
		// on (settingOverrides; -1 the player's). The defaults are the game's.
		int viewDistance = 50; // in chunks, 1..50
		int lodStrength = 1;   // 0 off .. 5
		int grassDetail = 1;   // 0 low, 1 medium, 2 high, 3 ultra
		ShellSettings shells;
	};

	struct Field
	{
		const char *key;
		float *f;
		int *i;
	};

	std::vector<Field> fields(Preset &p)
	{
		ShellSettings &s = p.shells;
		return {
			{"grass", nullptr, &p.grass},
			{"bushBands", nullptr, &p.bushBands}, {"bladeBands", nullptr, &p.bladeBands},
			{"groundTint", nullptr, &p.groundTint}, {"rootFade", nullptr, &p.rootFade},
			{"groundShade", nullptr, &p.groundShade}, {"tuftJitter", nullptr, &p.tuftJitter},
			{"farCards", nullptr, &p.farCards}, {"farRecolour", nullptr, &p.farRecolour},
			{"trimTufts", nullptr, &p.trimTufts}, {"wideCopies", nullptr, &p.wideCopies},
			{"grassShadows", nullptr, &p.grassShadows}, {"sway", nullptr, &p.sway},
			{"curved", nullptr, &p.curved}, {"clump", nullptr, &p.clump},
			{"bladeColour", nullptr, &p.bladeColour}, {"bladeShapes", nullptr, &p.bladeShapes},
			{"bladeLight", nullptr, &p.bladeLight}, {"clumpShade", nullptr, &p.clumpShade},
			{"flowers", nullptr, &p.flowers}, {"bladeCards", nullptr, &p.bladeCards},
			{"bands", nullptr, &p.bands}, {"bandFrom", &p.bandFrom, nullptr}, {"bandTo", &p.bandTo, nullptr},
			{"steady", nullptr, &p.steady}, {"farPaint", nullptr, &p.farPaint},
			{"turf", nullptr, &p.turf}, {"psxAverage", nullptr, &p.psxAverage},
			{"taa", nullptr, &p.taa}, {"dof", nullptr, &p.dof},
			{"reach", &p.reach, nullptr}, {"density", &p.density, nullptr}, {"clumps", &p.clumps, nullptr},
			{"wind", &p.wind, nullptr}, {"still", nullptr, &p.still}, {"prepass", nullptr, &p.prepass},
			{"viewDistance", nullptr, &p.viewDistance}, {"lodStrength", nullptr, &p.lodStrength},
			{"grassDetail", nullptr, &p.grassDetail},
			{"shells.count", nullptr, &s.count}, {"shells.length", &s.length, nullptr},
			{"shells.distanceAttenuation", &s.distanceAttenuation, nullptr}, {"shells.density", &s.density, nullptr},
			{"shells.noiseMin", &s.noiseMin, nullptr}, {"shells.noiseMax", &s.noiseMax, nullptr},
			{"shells.thickness", &s.thickness, nullptr}, {"shells.curvature", &s.curvature, nullptr},
			{"shells.displacementStrength", &s.displacementStrength, nullptr},
			{"shells.red", &s.color.r, nullptr}, {"shells.green", &s.color.g, nullptr},
			{"shells.blue", &s.color.b, nullptr},
			{"shells.occlusionAttenuation", &s.occlusionAttenuation, nullptr},
			{"shells.occlusionBias", &s.occlusionBias, nullptr}, {"shells.reach", &s.reach, nullptr},
			{"shells.view", nullptr, &s.view},
		};
	}

	// A fixed view in a world: the eye's place (the feet 1.5 below) and
	// where it looks, in degrees. `world` is the world it is for (roadmap
	// P8): it is used in a world whose folder's name starts with it, so a
	// copy such as test2Tmp takes test2's; empty, in any world.
	struct Bookmark
	{
		std::string name;
		glm::dvec3 eye = {0.5, 10.0, 0.5};
		float yaw = 0, pitch = 0;
		std::string world;
	};

	std::vector<Bookmark> defaultBookmarks()
	{
		return {
			// The debug-grass field: grass blocks at y 8 (their tops at 8.5),
			// a tuft on each at y 9, so a standing eye is at 10.
			{"Eye level", {0.5, 10.0, 0.5}, 75.9f, -13.5f, "debug-grass"},
			{"Looking down", {0.5, 10.0, 0.5}, 75.9f, -60.f, "debug-grass"},
			{"Horizon", {0.5, 10.0, 0.5}, 75.9f, -2.f, "debug-grass"},
			// test2: a meadow at chunk (2, 2), tufts among bare tops (roadmap
			// P2 and P3's numbers), and a lawn of bare tops (P5).
			{"Meadow eye level", {40.5, 71.0, 40.5}, 75.9f, -13.5f, "test2"},
			{"Meadow looking down", {40.5, 71.0, 40.5}, 75.9f, -60.f, "test2"},
			{"Meadow horizon", {40.5, 71.0, 40.5}, 75.9f, -2.f, "test2"},
			{"Lawn eye level", {179.5, 71.0, -25.5}, 90.f, -13.5f, "test2"},
			{"Lawn looking down", {179.5, 71.0, -25.5}, 90.f, -60.f, "test2"},
			{"Lawn horizon", {179.5, 71.0, -25.5}, 90.f, -2.f, "test2"},
			// High over the meadow (2026-11-24): where the far grass ends.
			{"Meadow from above", {40.5, 120.0, 40.5}, 75.9f, -25.f, "test2"},
			{"Lawn from above", {179.5, 120.0, -25.5}, 90.f, -25.f, "test2"},
			{"Lawn from a hill", {179.5, 92.0, -25.5}, 90.f, -22.f, "test2"},
		};
	}

	std::vector<Preset> defaultPresets()
	{
		Preset cards;
		cards.name = "Cards";
		Preset blades = cards;
		blades.name = "Blades";
		blades.bushBands = 0;
		blades.bladeBands = 7;
		Preset none = cards;
		none.name = "No grass";
		none.grass = 0;
		Preset shells = cards;
		shells.name = "Shells";
		shells.shells.count = 16;
		// The game's default reach (Renderer::grassRadius), where the
		// bush's distance thinning shows (grassBushKeep*).
		Preset cards48 = cards;
		cards48.name = "Cards 48";
		cards48.reach = 48;
		// Roadmap G1: each technique alone, everything else off, at the
		// bench's reach. "Bare ground" is the floor they are measured from:
		// the grass's cells still gathered, nothing drawn of it.
		Preset bare = cards;
		bare.name = "Bare ground";
		bare.bushBands = 0;
		bare.bladeBands = 0;
		bare.groundTint = bare.rootFade = bare.groundShade = bare.tuftJitter = 0;
		bare.farCards = bare.farRecolour = 0;
		Preset onlyBush = bare;
		onlyBush.name = "Only bush";
		onlyBush.bushBands = 7;
		Preset onlyBlades = bare;
		onlyBlades.name = "Only blades";
		onlyBlades.bladeBands = 7;
		Preset onlyShells = bare;
		onlyShells.name = "Only shells";
		onlyShells.shells.count = 16;
		Preset onlyFar = bare;
		onlyFar.name = "Only far cards";
		onlyFar.farCards = 1;
		Preset onlyTint = bare;
		onlyTint.name = "Only ground tint";
		onlyTint.groundTint = 1;
		Preset onlyShade = bare;
		onlyShade.name = "Only ground shade";
		onlyShade.groundShade = 1;
		// Bands chosen: the bush up close, the blades beyond it.
		Preset mixed = cards;
		mixed.name = "Bush near + blades";
		mixed.bushBands = 1;
		mixed.bladeBands = 6;
		// Roadmap P2's before: every chunk's tufts launched, however far.
		// (Its tiles must match "Cards" pixel for pixel.)
		Preset untrimmed = cards;
		untrimmed.name = "Cards untrimmed";
		untrimmed.trimTufts = 0;
		// Roadmap P5's before: a bare top's sixteen copies at every distance.
		Preset sixteen = cards;
		sixteen.name = "Cards 16 copies";
		sixteen.wideCopies = 0;
		Preset sixteen48 = cards48;
		sixteen48.name = "Cards 48 16 copies";
		sixteen48.wideCopies = 0;
		// Roadmap G3: the curved blades in place of the bush, at the game's
		// reach.
		Preset curved = blades;
		curved.name = "Curved blades";
		curved.curved = 1;
		curved.reach = 32;
		Preset blades32 = blades;
		blades32.name = "Blades 32";
		blades32.reach = 32;
		Preset cards32 = cards;
		cards32.name = "Cards 32";
		cards32.reach = 32;
		// Roadmap M0: the low-poly mesh clump through the bush's path, at
		// the curved blades' reach.
		Preset clump32 = cards32;
		clump32.name = "Clump 32";
		clump32.clump = 1;
		// Roadmap M1: the curved blades as G3 left them, the sprite's texel,
		// to set beside "Curved blades" (which has the colour on).
		Preset curvedPlain = curved;
		curvedPlain.name = "Curved plain";
		curvedPlain.bladeColour = 0;
		// Roadmap M2: the curved blades all of G3's one kind, to set beside
		// "Curved blades" (which has the kinds on).
		Preset curvedOneKind = curved;
		curvedOneKind.name = "Curved one kind";
		curvedOneKind.bladeShapes = 0;
		// Roadmap M3: the curved blades without the sun through them or
		// their sheen, to set beside "Curved blades" (which has them on).
		Preset curvedNoLight = curved;
		curvedNoLight.name = "Curved no light";
		curvedNoLight.bladeLight = 0;
		// Roadmap M5: the curved blades over the dither's checkerboard, to
		// set beside "Curved blades" (whose ground's shade follows the
		// clumps).
		Preset curvedChecker = curved;
		curvedChecker.name = "Curved checkerboard";
		curvedChecker.clumpShade = 0;
		// Roadmap M6: the curved blades without the flowers, to set beside
		// "Curved blades" (which has them on).
		Preset curvedNoFlowers = curved;
		curvedNoFlowers.name = "Curved no flowers";
		curvedNoFlowers.flowers = 0;
		// Roadmap M7: the curved blades with the old far cards (the
		// tall-grass sprite, recoloured), to set beside "Curved blades"
		// (whose far cards are pictured from the blades).
		Preset curvedOldFar = curved;
		curvedOldFar.name = "Curved old far cards";
		curvedOldFar.bladeCards = 0;
		// Roadmap M8: the curved blades out to the old hand-over for every
		// tuft (0.62 to 0.95 of the reach), to set beside "Curved blades"
		// (whose tufts give way to the far cards by 29.5 blocks). And the four
		// styles at the game's longest reach, for M8's timed test.
		Preset curvedAll = curved;
		curvedAll.name = "Curved all blades";
		curvedAll.bands = 0;
		Preset curved48 = curved;
		curved48.name = "Curved 48";
		curved48.reach = 48;
		Preset curvedAll48 = curvedAll;
		curvedAll48.name = "Curved all blades 48";
		curvedAll48.reach = 48;
		Preset clump48 = clump32;
		clump48.name = "Clump 48";
		clump48.reach = 48;
		// The grass tops past the blades left bare (2026-11-24), to set
		// beside "Curved blades" (whose far grass is painted on the ground).
		Preset curvedUnpainted = curved;
		curvedUnpainted.name = "Curved unpainted";
		curvedUnpainted.farPaint = 0;
		curvedUnpainted.turf = 0;
		// Without the turf (2026-11-24): the far cards, then the paint, to set
		// beside "Curved blades" (whose far grass is the turf).
		Preset curvedNoTurf = curved;
		curvedNoTurf.name = "Curved no turf";
		curvedNoTurf.turf = 0;
		return {cards, blades, none, shells, cards48, curved, blades32, cards32, bare, onlyBush, onlyBlades, onlyShells, onlyFar, onlyTint,
			onlyShade, mixed, untrimmed, sixteen, sixteen48, clump32, curvedPlain, curvedOneKind, curvedNoLight, curvedChecker,
			curvedNoFlowers, curvedOldFar, curvedAll, curved48, curvedAll48, clump48, curvedUnpainted, curvedNoTurf};
	}

	struct Tile
	{
		std::string preset, bookmark;
		std::vector<unsigned char> rgba;
		int width = 0, height = 0;
		std::vector<wgpuWorld::GpuPassTime> times;
		wgpuWorld::GrassCounts counts;
		wgpuWorld::SceneCounts scene;
		Preset held; // what was in effect: the switches, the renderer's and the world's settings
		bool sceneMoved = false; // the chunks or faces changed while it was timed
	};

	// The contact sheet's run: each preset from each bookmark, in turn.
	struct Sheet
	{
		bool active = false;
		std::vector<int> presets;
		size_t tile = 0;            // presets x bookmarks, bookmarks fastest
		int phase = 0;              // 0 waiting for the world, 1 settling, 2 timing, 3 waiting for the pixels
		int frames = 0;             // in this phase
		std::vector<Tile> tiles;
		std::string out = "grassContactSheet.png";
		bool pixelsIn = false;
		std::vector<unsigned char> pixels;
		int pixelWidth = 0, pixelHeight = 0;
		bool done = false;
		bool quitAfter = false;     // a scripted sheet ends the run
		int settle = 150;           // this tile's settling frames
		wgpuWorld::SceneCounts scene; // the last frame's, to see the world settle
		int steadySince = 0;        // the frame in this phase the scene last changed
		bool sceneMoved = false;    // it changed while timed
	};

	// How long a tile takes: the world settles (the grass's cells, the
	// shadows, the auto exposure), then its times are gathered.
	constexpr int sheetStartFrames = 360;
	constexpr int sheetSettleFrames = 150;
	constexpr int sheetTimeFrames = 180;
	// The scene must hold still this long before timing, but no longer
	// than the limit is waited.
	constexpr int sheetSteadyFrames = 90;
	constexpr int sheetLoadLimitFrames = 7200;

	// The renderer's grass values as the game started them, before any
	// preset (Back to my settings).
	struct MySettings
	{
		bool taken = false;
		float density = 1.f;
		float clumps = 1.f;
		ShellSettings shells;
		bool zprepass = false;
	};

	struct Bench
	{
		MySettings mine;
		bool loaded = false;
		std::string path = RESOURCES_PATH "grassBench.txt";
		std::vector<Preset> presets;
		std::vector<Bookmark> allBookmarks; // every one, as the file holds them
		std::vector<Bookmark> bookmarks;    // this world's (chooseBookmarks)
		std::string world;                  // which world's (OURCRAFT_GRASS_WORLD, or the world's folder)
		float dayTime = 0.25f;     // noon
		float stillTime = 10.f;    // the clock, in seconds, while it is held

		bool on = false;           // holding: the day time, wind, clock, the preset's switches
		Preset current;            // the switches held (and the last applied preset's name)
		int bookmark = -1;
		bool holdCamera = false;
		bool timing = true;
		bool ownPass = true;
		bool countFragments = true;
		bool window = false;
		char saveName[64] = "";
		std::string message;
		std::vector<wgpuWorld::GpuPassTime> mark; // "Mark": the times compared against
		Sheet sheet;
		bool quit = false;
		long long frame = 0;
	};

	Bench &bench()
	{
		static Bench b;
		return b;
	}

	std::string trim(const std::string &s)
	{
		const size_t a = s.find_first_not_of(" \t\r\n");
		if (a == std::string::npos) { return ""; }
		const size_t b = s.find_last_not_of(" \t\r\n");
		return s.substr(a, b - a + 1);
	}

	// The file: "[preset Name]" and "[bookmark Name]" sections of
	// "key = value" lines, and a "[bench]" section; # starts a comment.
	bool loadFile()
	{
		Bench &b = bench();
		std::ifstream in(b.path);
		if (!in) { return false; }
		std::vector<Preset> presets;
		std::vector<Bookmark> bookmarks;
		enum { None, InBench, InPreset, InBookmark } section = None;
		std::string line;
		int number = 0;
		while (std::getline(in, line))
		{
			number++;
			if (const size_t hash = line.find('#'); hash != std::string::npos) { line = line.substr(0, hash); }
			line = trim(line);
			if (line.empty()) { continue; }
			if (line.front() == '[' && line.back() == ']')
			{
				const std::string head = trim(line.substr(1, line.size() - 2));
				if (head == "bench") { section = InBench; }
				else if (head.rfind("preset ", 0) == 0)
				{
					section = InPreset;
					presets.push_back({});
					presets.back().name = trim(head.substr(7));
				}
				else if (head.rfind("bookmark ", 0) == 0)
				{
					section = InBookmark;
					bookmarks.push_back({});
					bookmarks.back().name = trim(head.substr(9));
				}
				else { std::cout << "grass bench: " << b.path << ":" << number << ": unknown section " << head << "\n"; section = None; }
				continue;
			}
			const size_t equals = line.find('=');
			if (equals == std::string::npos) { continue; }
			const std::string key = trim(line.substr(0, equals));
			const std::string value = trim(line.substr(equals + 1));
			bool known = false;
			if (section == InBench)
			{
				if (key == "dayTime") { b.dayTime = (float)std::atof(value.c_str()); known = true; }
				if (key == "stillTime") { b.stillTime = (float)std::atof(value.c_str()); known = true; }
				// The grass's fragment count pass (drawn again with no depth
				// test, on most frames, inside the frame's timed span) and its
				// own pass: off and off time the frame as the game draws it.
				if (key == "countFragments") { b.countFragments = std::atoi(value.c_str()) != 0; known = true; }
				if (key == "ownPass") { b.ownPass = std::atoi(value.c_str()) != 0; known = true; }
				// The GPU timestamp queries: off for runs timed by the clock alone.
				if (key == "timing") { b.timing = std::atoi(value.c_str()) != 0; known = true; }
			}
			else if (section == InPreset)
			{
				for (const Field &f : fields(presets.back()))
				{
					if (key != f.key) { continue; }
					if (f.f) { *f.f = (float)std::atof(value.c_str()); } else { *f.i = std::atoi(value.c_str()); }
					known = true;
				}
			}
			else if (section == InBookmark)
			{
				Bookmark &m = bookmarks.back();
				if (key == "eye")
				{
					known = std::sscanf(value.c_str(), "%lf , %lf , %lf", &m.eye.x, &m.eye.y, &m.eye.z) == 3;
				}
				if (key == "look") { known = std::sscanf(value.c_str(), "%f , %f", &m.yaw, &m.pitch) == 2; }
				if (key == "world") { m.world = value; known = true; }
			}
			if (!known) { std::cout << "grass bench: " << b.path << ":" << number << ": not understood: " << line << "\n"; }
		}
		if (!presets.empty()) { b.presets = presets; }
		if (!bookmarks.empty()) { b.allBookmarks = bookmarks; }
		return true;
	}

	bool saveFile()
	{
		Bench &b = bench();
		std::ofstream out(b.path);
		if (!out) { return false; }
		out << "# The grass test bench (docs/roadmap.md, G0): named presets of the grass\n"
			"# settings and the camera's bookmarks. A bookmark's world is the world it is\n"
			"# used in (any whose folder's name starts with it; none: any world). The game\n"
			"# writes this file when a preset is saved from the bench's window.\n\n";
		out << "[bench]\ndayTime = " << b.dayTime << "   # 0.25 is noon\nstillTime = " << b.stillTime
			<< "   # the animation's clock while it is held, seconds\ncountFragments = " << (b.countFragments ? 1 : 0)
			<< "   # the grass's fragment count pass (dear: it is inside the frame's time)\nownPass = "
			<< (b.ownPass ? 1 : 0) << "   # the grass in a pass of its own, timed alone\ntiming = " << (b.timing ? 1 : 0)
			<< "   # the GPU timestamp queries\n\n";
		for (Bookmark &m : b.allBookmarks)
		{
			out << "[bookmark " << m.name << "]\neye = " << m.eye.x << ", " << m.eye.y << ", " << m.eye.z
				<< "\nlook = " << m.yaw << ", " << m.pitch << "   # yaw, pitch in degrees\n";
			if (!m.world.empty()) { out << "world = " << m.world << "\n"; }
			out << "\n";
		}
		for (Preset &p : b.presets)
		{
			out << "[preset " << p.name << "]\n";
			for (const Field &f : fields(p))
			{
				out << f.key << " = ";
				if (f.f) { out << *f.f; } else { out << *f.i; }
				out << "\n";
			}
			out << "\n";
		}
		return (bool)out;
	}

	// The bookmarks for the world being played (roadmap P8): those whose
	// world its name starts with, and those for any world. If none are
	// for it (a copy named otherwise: OURCRAFT_GRASS_WORLD names the
	// world it is a copy of), every bookmark, as before worlds were kept.
	void chooseBookmarks()
	{
		Bench &b = bench();
		if (const char *env = std::getenv("OURCRAFT_GRASS_WORLD")) { b.world = env; }
		else
		{
			b.world = getHostedWorldPath();
			if (const size_t slash = b.world.find_last_of("/\\"); slash != std::string::npos)
			{
				b.world = b.world.substr(slash + 1);
			}
		}
		b.bookmarks.clear();
		bool own = false;
		for (const Bookmark &m : b.allBookmarks)
		{
			const bool forThis = !m.world.empty() && b.world.rfind(m.world, 0) == 0;
			if (forThis || m.world.empty()) { b.bookmarks.push_back(m); }
			own = own || forThis;
		}
		if (!own)
		{
			std::cout << "grass bench: no bookmarks for the world " << (b.world.empty() ? "(none)" : b.world)
				<< " (OURCRAFT_GRASS_WORLD names the world a copy is of); every bookmark\n";
			b.bookmarks = b.allBookmarks;
		}
	}

	void load()
	{
		Bench &b = bench();
		b.loaded = true;
		b.presets = defaultPresets();
		b.allBookmarks = defaultBookmarks();
		const bool fromFile = loadFile();
		chooseBookmarks();
		if (fromFile)
		{
			std::cout << "grass bench: " << b.presets.size() << " presets, " << b.allBookmarks.size()
				<< " bookmarks from " << b.path << ", " << b.bookmarks.size() << " of them for " << b.world << "\n";
		}
		else
		{
			std::cout << "grass bench: no " << b.path << "; the built-in presets and " << b.bookmarks.size()
				<< " bookmarks for " << b.world << "\n";
		}
	}

	int findPreset(const std::string &name)
	{
		const Bench &b = bench();
		for (size_t i = 0; i < b.presets.size(); i++) { if (b.presets[i].name == name) { return (int)i; } }
		return -1;
	}

	int findBookmark(const std::string &name)
	{
		const Bench &b = bench();
		for (size_t i = 0; i < b.bookmarks.size(); i++) { if (b.bookmarks[i].name == name) { return (int)i; } }
		const int n = std::atoi(name.c_str());
		if (n >= 1 && n <= (int)b.bookmarks.size()) { return n - 1; }
		return -1;
	}

	// The player's own grass values, kept once the game has set them (its
	// first frames run the renderer's environment overrides) and before a
	// preset changes them.
	void keepMySettings(Renderer &renderer)
	{
		Bench &b = bench();
		if (b.mine.taken || b.on) { return; }
		b.mine.taken = true;
		b.mine.density = renderer.grassDensity;
		b.mine.clumps = renderer.grassClumps;
		b.mine.shells = renderer.shells;
		b.mine.zprepass = renderer.zprepass;
	}

	// Back to my settings: the bench off (its switches, view distance, LOD
	// and grass detail give way to the player's), the camera let go, and the
	// renderer's grass values as the game started them. The far cards'
	// tuning is left as it is (its own Reset).
	void backToMySettings(Renderer &renderer)
	{
		Bench &b = bench();
		keepMySettings(renderer);
		b.on = false;
		b.holdCamera = false;
		renderer.grassDensity = b.mine.density;
		renderer.grassClumps = b.mine.clumps;
		renderer.shells = b.mine.shells;
		renderer.zprepass = b.mine.zprepass;
		b.message = "Back to your settings";
		wgpuWorld::resetGpuTimes();
	}

	void applyPreset(int index, Renderer &renderer)
	{
		Bench &b = bench();
		if (index < 0 || index >= (int)b.presets.size()) { return; }
		keepMySettings(renderer);
		const Preset &p = b.presets[index];
		b.current = p;
		renderer.grassRadius = p.reach;
		renderer.grassDensity = p.density;
		renderer.grassClumps = p.clumps;
		renderer.shells = p.shells;
		if (p.prepass >= 0) { renderer.zprepass = p.prepass != 0; }
		b.on = true;
		wgpuWorld::resetGpuTimes();
	}

	// The renderer's settings and the bench's switches, as a preset.
	Preset capture(const Renderer &renderer, const std::string &name)
	{
		Preset p = bench().current;
		p.name = name;
		p.reach = renderer.grassRadius;
		p.density = renderer.grassDensity;
		p.clumps = renderer.grassClumps;
		p.shells = renderer.shells;
		return p;
	}

	// What a tile was drawn with: the switches held, the renderer's own and
	// the world's settings in effect (an OURCRAFT_ override included).
	Preset inEffect(const Renderer &renderer)
	{
		Preset p = capture(renderer, bench().current.name);
		p.prepass = renderer.zprepass ? 1 : 0;
		p.viewDistance = viewDistanceInEffect();
		p.lodStrength = lodStrengthInEffect();
		p.grassDetail = grassDetailInEffect();
		return p;
	}

	const char *grassDetailName(int detail)
	{
		static const char *names[] = {"low", "medium", "high", "ultra"};
		return detail >= 0 && detail <= 3 ? names[detail] : "?";
	}

	// Whether holding a preset changes the view distance or LOD strength in
	// effect now, so the chunks load and rebake.
	bool worldMoves(const Preset &p)
	{
		const SettingOverrides before = settingOverrides();
		settingOverrides() = {p.viewDistance, p.lodStrength, p.grassDetail};
		const int viewDistance = viewDistanceInEffect(), lodStrength = lodStrengthInEffect();
		settingOverrides() = before;
		return viewDistance != viewDistanceInEffect() || lodStrength != lodStrengthInEffect();
	}

	void holdBookmark(int index)
	{
		Bench &b = bench();
		if (b.bookmarks.empty()) { return; }
		const int n = (int)b.bookmarks.size();
		b.bookmark = ((index % n) + n) % n;
		b.holdCamera = true;
		b.on = true;
		wgpuWorld::resetGpuTimes();
	}

	const wgpuWorld::GpuPassTime *findTime(const std::vector<wgpuWorld::GpuPassTime> &times, const char *name)
	{
		for (const auto &t : times) { if (t.name && std::strcmp(t.name, name) == 0) { return &t; } }
		return nullptr;
	}

	std::string shortCount(double v)
	{
		char text[32];
		if (v >= 1e6) { std::snprintf(text, sizeof(text), "%.2fM", v / 1e6); }
		else if (v >= 1e4) { std::snprintf(text, sizeof(text), "%.1fk", v / 1e3); }
		else { std::snprintf(text, sizeof(text), "%.0f", v); }
		return text;
	}

	// ---- The contact sheet -------------------------------------------------

	struct Font
	{
		std::vector<unsigned char> data;
		stbtt_fontinfo info = {};
		float scale = 0;
		int ascent = 0;
		bool ok = false;
	};

	bool loadFont(Font &font, float pixelHeight)
	{
		std::ifstream in(RESOURCES_PATH "assets/ui/font.ttf", std::ios::binary);
		if (!in) { return false; }
		font.data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
		if (!stbtt_InitFont(&font.info, font.data.data(), stbtt_GetFontOffsetForIndex(font.data.data(), 0))) { return false; }
		font.scale = stbtt_ScaleForPixelHeight(&font.info, pixelHeight);
		int descent = 0, gap = 0;
		stbtt_GetFontVMetrics(&font.info, &font.ascent, &descent, &gap);
		font.ok = true;
		return true;
	}

	// Text onto an RGBA picture, its top at y.
	void drawText(std::vector<unsigned char> &image, int width, int height, int x, int y, const std::string &text,
		const Font &font, glm::vec3 colour)
	{
		if (!font.ok) { return; }
		const int baseline = y + (int)std::lround(font.ascent * font.scale);
		float pen = (float)x;
		for (size_t i = 0; i < text.size(); i++)
		{
			const int c = (unsigned char)text[i];
			int advance = 0, bearing = 0;
			stbtt_GetCodepointHMetrics(&font.info, c, &advance, &bearing);
			int w = 0, h = 0, xoff = 0, yoff = 0;
			unsigned char *bitmap = stbtt_GetCodepointBitmap(&font.info, 0, font.scale, c, &w, &h, &xoff, &yoff);
			for (int by = 0; bitmap && by < h; by++)
			{
				for (int bx = 0; bx < w; bx++)
				{
					const int px = (int)pen + xoff + bx, py = baseline + yoff + by;
					if (px < 0 || py < 0 || px >= width || py >= height) { continue; }
					const float a = bitmap[by * w + bx] / 255.f;
					unsigned char *d = &image[((size_t)py * width + px) * 4];
					for (int k = 0; k < 3; k++) { d[k] = (unsigned char)std::lround(d[k] * (1.f - a) + colour[k] * 255.f * a); }
				}
			}
			if (bitmap) { stbtt_FreeBitmap(bitmap, nullptr); }
			pen += advance * font.scale;
			if (i + 1 < text.size()) { pen += font.scale * stbtt_GetCodepointKernAdvance(&font.info, c, (unsigned char)text[i + 1]); }
		}
	}

	// A tile's three lines: what it is, its GPU times, its counts.
	std::vector<std::string> tileLines(const Tile &t)
	{
		char text[256];
		std::vector<std::string> lines;
		std::snprintf(text, sizeof(text), "   (view %d, LOD %d, detail %s; %llu chunks, %s faces)",
			t.held.viewDistance, t.held.lodStrength, grassDetailName(t.held.grassDetail),
			(unsigned long long)t.scene.visibleChunks, shortCount((double)t.scene.opaqueFaces).c_str());
		lines.push_back(t.preset + "  /  " + t.bookmark + text + (t.sceneMoved ? "  SCENE MOVED" : ""));
		const auto *grass = findTime(t.times, "grass");
		const auto *opaque = findTime(t.times, "opaque");
		const auto *frame = findTime(t.times, "frame");
		const auto *count = findTime(t.times, "grass count");
		std::snprintf(text, sizeof(text), "GPU ms: grass %.2f +- %.2f   opaque %.2f   frame %.2f   (%d readings%s)",
			grass ? grass->mean : 0.0, grass ? grass->spread : 0.0, opaque ? opaque->mean : 0.0,
			frame ? frame->mean : 0.0, grass ? grass->samples : 0,
			count ? ", the count pass apart" : "");
		lines.push_back(text);
		const auto &c = t.counts;
		std::string fragments = c.fragmentsCounted
			? shortCount(c.fragmentsShaded) + " fragments, " + shortCount(c.fragmentsOnTop) + " on top"
			: "fragments not counted";
		lines.push_back("cells " + shortCount((double)c.tuftCells) + " tufts + " + shortCount((double)c.bareCells)
			+ " bare   instances " + shortCount((double)c.instances) + "   triangles " + shortCount((double)c.triangles)
			+ "   " + fragments);
		return lines;
	}

	void writeSheet()
	{
		Bench &b = bench();
		Sheet &s = b.sheet;
		if (s.tiles.empty()) { std::cout << "grass bench: no tiles to write\n"; return; }
		const int columns = std::max<int>(1, (int)b.bookmarks.size());
		const int rows = ((int)s.tiles.size() + columns - 1) / columns;
		// Each picture brought down by a whole factor, to about 640 across.
		const int factor = std::max(1, s.tiles[0].width / 640);
		const int tileW = s.tiles[0].width / factor, tileH = s.tiles[0].height / factor;
		const int margin = 10, lineH = 18, labelH = 3 * lineH + 8, headerH = 2 * lineH + 16;
		const int width = margin + columns * (tileW + margin);
		const int height = headerH + rows * (tileH + labelH + margin);
		std::vector<unsigned char> image((size_t)width * height * 4, 0);
		for (size_t i = 0; i < image.size(); i += 4) { image[i] = 24; image[i + 1] = 26; image[i + 2] = 30; image[i + 3] = 255; }

		Font font;
		if (!loadFont(font, 15.f)) { std::cout << "grass bench: no font for the labels\n"; }
		char header[256];
		const std::time_t now = std::time(nullptr);
		char when[64];
		std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M", std::localtime(&now));
		std::snprintf(header, sizeof(header), "Grass bench contact sheet, %s. Frames %dx%d, day time %.3f, clear weather, wind and clock held.",
			when, s.tiles[0].width, s.tiles[0].height, b.dayTime);
		drawText(image, width, height, margin, 8, header, font, {0.95f, 0.95f, 0.95f});
		drawText(image, width, height, margin, 8 + lineH,
			"GPU ms: timestamp queries, the mean of the readings and its spread (one reading's standard deviation).",
			font, {0.7f, 0.7f, 0.7f});

		for (size_t t = 0; t < s.tiles.size(); t++)
		{
			const Tile &tile = s.tiles[t];
			const int col = (int)t % columns, row = (int)t / columns;
			const int x0 = margin + col * (tileW + margin), y0 = headerH + row * (tileH + labelH + margin);
			for (int y = 0; y < tileH; y++)
			{
				for (int x = 0; x < tileW; x++)
				{
					int sum[3] = {};
					for (int dy = 0; dy < factor; dy++)
					{
						for (int dx = 0; dx < factor; dx++)
						{
							const int sx = std::min(x * factor + dx, tile.width - 1), sy = std::min(y * factor + dy, tile.height - 1);
							const unsigned char *p = &tile.rgba[((size_t)sy * tile.width + sx) * 4];
							for (int k = 0; k < 3; k++) { sum[k] += p[k]; }
						}
					}
					unsigned char *d = &image[((size_t)(y0 + y) * width + x0 + x) * 4];
					for (int k = 0; k < 3; k++) { d[k] = (unsigned char)(sum[k] / (factor * factor)); }
				}
			}
			const std::vector<std::string> lines = tileLines(tile);
			for (size_t l = 0; l < lines.size(); l++)
			{
				drawText(image, width, height, x0, y0 + tileH + 4 + (int)l * lineH, lines[l], font,
					l == 0 ? glm::vec3(1.f, 0.9f, 0.6f) : glm::vec3(0.85f, 0.85f, 0.85f));
			}
		}

		if (stbi_write_png(s.out.c_str(), width, height, 4, image.data(), width * 4))
		{
			std::cout << "grass bench: contact sheet " << s.out << " (" << width << "x" << height << ", "
				<< s.tiles.size() << " tiles)\n";
		}
		else { std::cout << "grass bench: could not write " << s.out << "\n"; }

		// The numbers, a row a tile.
		std::string tsvPath = s.out;
		if (const size_t dot = tsvPath.rfind('.'); dot != std::string::npos) { tsvPath = tsvPath.substr(0, dot); }
		tsvPath += ".tsv";
		std::ofstream tsv(tsvPath);
		std::vector<const char *> names;
		for (const Tile &tile : s.tiles)
		{
			for (const auto &time : tile.times)
			{
				if (std::none_of(names.begin(), names.end(), [&](const char *n) { return std::strcmp(n, time.name) == 0; }))
				{
					names.push_back(time.name);
				}
			}
		}
		// Every setting the times depend on, as in effect for the tile (the
		// preset's switches, the world's settings, the frame's size), and
		// the scene drawn, then the grass's counts and the times.
		tsv << "preset\tbookmark";
		{
			Preset names;
			for (const Field &f : fields(names)) { tsv << "\t" << f.key; }
		}
		tsv << "\twidth\theight\tworld width\tworld height\tvisible chunks\topaque faces\thalf-detail faces\ttuft faces trimmed"
			"\tshadow 0 faces\tshadow 1 faces\tshadow 2 faces\tscene moved";
		tsv << "\ttuft cells\tbare cells\tinstances\ttriangles\tfragments\tfragments on top";
		for (const char *n : names) { tsv << "\t" << n << " ms\t" << n << " spread\t" << n << " readings"; }
		tsv << "\n";
		for (const Tile &tile : s.tiles)
		{
			const auto &c = tile.counts;
			tsv << tile.preset << "\t" << tile.bookmark;
			Preset held = tile.held;
			for (const Field &f : fields(held))
			{
				tsv << "\t";
				if (f.f) { tsv << *f.f; } else { tsv << *f.i; }
			}
			tsv << "\t" << tile.width << "\t" << tile.height << "\t" << tile.scene.worldWidth << "\t"
				<< tile.scene.worldHeight << "\t" << tile.scene.visibleChunks << "\t"
				<< tile.scene.opaqueFaces << "\t" << tile.scene.halfDetailFaces << "\t" << tile.scene.tuftFacesTrimmed
				<< "\t" << tile.scene.shadowFaces[0] << "\t" << tile.scene.shadowFaces[1] << "\t" << tile.scene.shadowFaces[2]
				<< "\t" << (tile.sceneMoved ? 1 : 0);
			tsv << "\t" << c.tuftCells << "\t" << c.bareCells << "\t" << c.instances << "\t" << c.triangles << "\t";
			if (c.fragmentsCounted) { tsv << c.fragmentsShaded << "\t" << c.fragmentsOnTop; } else { tsv << "\t"; }
			for (const char *n : names)
			{
				const auto *time = findTime(tile.times, n);
				if (time) { tsv << "\t" << time->mean << "\t" << time->spread << "\t" << time->samples; }
				else { tsv << "\t\t\t"; }
			}
			tsv << "\n";
			for (const std::string &line : tileLines(tile)) { std::cout << "grass bench:   " << line << "\n"; }
		}
		std::cout << "grass bench: numbers in " << tsvPath << "\n";
	}

	void startSheet(const std::string &list)
	{
		Bench &b = bench();
		Sheet &s = b.sheet;
		s = Sheet{};
		if (list == "all" || list.empty())
		{
			for (size_t i = 0; i < b.presets.size(); i++) { s.presets.push_back((int)i); }
		}
		else
		{
			std::stringstream names(list);
			std::string name;
			while (std::getline(names, name, ','))
			{
				const int index = findPreset(trim(name));
				if (index < 0) { std::cout << "grass bench: no preset named " << trim(name) << "\n"; continue; }
				s.presets.push_back(index);
			}
		}
		if (s.presets.empty() || b.bookmarks.empty())
		{
			std::cout << "grass bench: nothing to put on a contact sheet\n";
			return;
		}
		s.active = true;
		b.timing = true;
		b.on = true;
		// The world loads at the first preset's settings, not the player's.
		b.current = b.presets[s.presets[0]];
		std::cout << "grass bench: a contact sheet of " << s.presets.size() << " presets from "
			<< b.bookmarks.size() << " bookmarks\n";
	}

	void stepSheet(Renderer &renderer)
	{
		Bench &b = bench();
		Sheet &s = b.sheet;
		if (!s.active) { return; }
		s.frames++;
		const size_t tiles = s.presets.size() * b.bookmarks.size();
		switch (s.phase)
		{
			case 0: // the world loading and the first readings coming
				if (s.frames < sheetStartFrames || !wgpuWorld::gpuTimingAvailable()) { return; }
				s.phase = 1;
				s.frames = 0;
				[[fallthrough]];
			case 1:
				if (s.frames == 1 || s.frames == 0)
				{
					const int preset = s.presets[s.tile / b.bookmarks.size()];
					// Another view distance or LOD strength: the chunks load
					// and rebake, so wait as long as at the start.
					s.settle = worldMoves(b.presets[preset]) ? sheetStartFrames : sheetSettleFrames;
					applyPreset(preset, renderer);
					holdBookmark((int)(s.tile % b.bookmarks.size()));
					s.steadySince = s.frames;
					std::cout << "grass bench: tile " << s.tile + 1 << " of " << tiles << ": "
						<< b.presets[preset].name << " / " << b.bookmarks[b.bookmark].name << "\n";
				}
				{
					// And the world loaded: the chunks drawn and their faces
					// the same for a while. At view distance 50 the faces on
					// debug-grass keep growing for about 3500 frames (the
					// start's fixed wait timed 1177 chunks of 2226).
					const wgpuWorld::SceneCounts scene = wgpuWorld::sceneCounts();
					if (scene.visibleChunks != s.scene.visibleChunks || scene.opaqueFaces != s.scene.opaqueFaces)
					{
						s.scene = scene;
						s.steadySince = s.frames;
					}
					if (s.frames < s.settle) { return; }
					if (s.frames - s.steadySince < sheetSteadyFrames)
					{
						if (s.frames < sheetLoadLimitFrames) { return; }
						std::cout << "grass bench: the world still changing after " << s.frames
							<< " frames; timing it anyway\n";
					}
				}
				wgpuWorld::resetGpuTimes();
				s.phase = 2;
				s.frames = 0;
				s.sceneMoved = false;
				return;
			case 2:
				{
					const wgpuWorld::SceneCounts scene = wgpuWorld::sceneCounts();
					if (scene.visibleChunks != s.scene.visibleChunks || scene.opaqueFaces != s.scene.opaqueFaces)
					{
						s.sceneMoved = true;
					}
				}
				if (s.frames < sheetTimeFrames) { return; }
				{
					Tile tile;
					tile.preset = b.presets[s.presets[s.tile / b.bookmarks.size()]].name;
					tile.bookmark = b.bookmarks[s.tile % b.bookmarks.size()].name;
					tile.times = wgpuWorld::gpuPassTimes();
					tile.counts = wgpuWorld::grassCounts();
					tile.scene = wgpuWorld::sceneCounts();
					tile.held = inEffect(renderer);
					tile.sceneMoved = s.sceneMoved;
					if (s.sceneMoved) { std::cout << "grass bench: the scene changed while this tile was timed\n"; }
					s.tiles.push_back(std::move(tile));
				}
				s.pixelsIn = false;
				wgpuWindow::requestScreenshotPixels([](const std::vector<unsigned char> &pixels, int width, int height)
				{
					Sheet &sheet = bench().sheet;
					sheet.pixels = pixels;
					sheet.pixelWidth = width;
					sheet.pixelHeight = height;
					sheet.pixelsIn = true;
				});
				s.phase = 3;
				s.frames = 0;
				return;
			case 3:
				if (!s.pixelsIn)
				{
					if (s.frames > 60) { std::cout << "grass bench: no frame captured; stopping\n"; s.active = false; b.quit = true; }
					return;
				}
				{
					Tile &tile = s.tiles.back();
					tile.rgba.swap(s.pixels);
					tile.width = s.pixelWidth;
					tile.height = s.pixelHeight;
				}
				s.tile++;
				s.frames = 0;
				if (s.tile < tiles) { s.phase = 1; return; }
				writeSheet();
				s.active = false;
				s.done = true;
				b.quit = s.quitAfter;
				return;
		}
	}

	void followEnvironment(Renderer &renderer)
	{
		Bench &b = bench();
		if (const char *env = std::getenv("OURCRAFT_GRASS_BENCH")) { b.window = std::atoi(env) != 0; }
		if (const char *env = std::getenv("OURCRAFT_GRASS_PRESET"))
		{
			const int index = findPreset(env);
			if (index >= 0) { applyPreset(index, renderer); }
			else { std::cout << "grass bench: OURCRAFT_GRASS_PRESET: no preset named " << env << "\n"; }
		}
		if (const char *env = std::getenv("OURCRAFT_GRASS_BOOKMARK"))
		{
			const int index = findBookmark(env);
			if (index >= 0) { holdBookmark(index); }
			else { std::cout << "grass bench: OURCRAFT_GRASS_BOOKMARK: no bookmark " << env << "\n"; }
		}
		if (const char *env = std::getenv("OURCRAFT_GRASS_SHEET"))
		{
			if (const char *out = std::getenv("OURCRAFT_GRASS_SHEET_OUT")) { b.sheet.out = out; }
			const std::string out = b.sheet.out;
			startSheet(env);
			b.sheet.out = out;
			b.sheet.quitAfter = true;
		}
	}
}

void update(Renderer &renderer)
{
	Bench &b = bench();
	b.frame++;
	if (!b.loaded)
	{
		load();
		followEnvironment(renderer);
	}
	if (b.frame == 10) { keepMySettings(renderer); }
	stepSheet(renderer);

	if (b.on)
	{
		renderer.grassBladesOverride = b.current.grass != 0 ? 1 : 0;
		renderer.grassWindOverride = std::clamp(b.current.wind, 0.f, 1.f);
		renderer.animationTimeOverride = b.current.still ? b.stillTime : -1.f;
		settingOverrides() = {b.current.viewDistance, b.current.lodStrength, b.current.grassDetail};
	}
	else
	{
		settingOverrides() = {};
		renderer.grassBladesOverride = -1;
		renderer.grassWindOverride = -1.f;
		renderer.animationTimeOverride = -1.f;
	}
	wgpuWorld::setGpuTiming(b.timing && (b.on || b.window || b.sheet.active));
	wgpuWorld::setGrassOwnPass(b.on && b.ownPass);
	{
		wgpuWorld::GrassTechniques t;
		if (b.on)
		{
			const Preset &p = b.current;
			t.bushBands = (uint32_t)std::clamp(p.bushBands, 0, 7);
			t.bladeBands = std::clamp(p.bladeBands, -1, 7);
			t.groundTint = p.groundTint != 0;
			t.rootFade = p.rootFade != 0;
			t.groundShade = p.groundShade != 0;
			t.tuftJitter = p.tuftJitter != 0;
			t.farCards = p.farCards != 0;
			t.farRecolour = p.farRecolour != 0;
			t.trimFarTufts = p.trimTufts != 0;
			t.wideCopies = p.wideCopies != 0;
			t.grassShadows = p.grassShadows != 0;
			t.sway = p.sway != 0;
			t.curvedBlades = p.curved != 0;
			t.lowPolyClump = p.clump != 0;
			t.bladeColour = p.bladeColour != 0;
			t.bladeShapes = p.bladeShapes != 0;
			t.bladeLight = p.bladeLight != 0;
			t.clumpShade = p.clumpShade != 0;
			t.flowers = p.flowers != 0;
			t.bladeCards = p.bladeCards != 0;
			t.bands = p.bands != 0;
			t.bandFrom = std::max(p.bandFrom, 0.f);
			t.bandTo = std::max(p.bandTo, 0.f);
			t.steadyBlades = p.steady != 0;
			t.farPaint = p.farPaint != 0;
			t.turf = p.turf != 0;
			t.turfThin = turfThinSetting();
			t.farTurfSteps = farTurfStepsSetting();
			t.farCardThick = farCardThickSetting();
			t.farCardMatched = farCardMatchedSetting();
			t.groundFade = groundFadeSetting();
			t.psxAverage = p.psxAverage != 0;
			t.taa = p.taa != 0;
			t.dof = p.dof != 0;
		}
		else
		{
			// The player's settings (roadmap F3, F4); the bench's preset
			// holds them while it is on.
			t.grassShadows = getShadingSettings().grassShadows != 0;
			// OURCRAFT_GRASS_SWAY=0|1 holds the Grass sway setting for test
			// runs.
			static const int swayFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_SWAY");
				return env ? std::atoi(env) : -1;
			}();
			t.sway = (swayFromEnvironment >= 0 ? swayFromEnvironment : getShadingSettings().grassSway) != 0;
			// Roadmap M6: the Grass flowers setting; OURCRAFT_GRASS_FLOWERS=0|1
			// holds it for test runs.
			static const int flowersFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_FLOWERS");
				return env ? std::atoi(env) : -1;
			}();
			t.flowers = (flowersFromEnvironment >= 0 ? flowersFromEnvironment : getShadingSettings().grassFlowers) != 0;
			// Roadmap M7: the Grass far cards setting (1 pictured from the
			// blades, 0 the old sprite cards); OURCRAFT_GRASS_FAR_CARDS=0|1
			// holds it for test runs.
			static const int bladeCardsFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_FAR_CARDS");
				return env ? std::atoi(env) : -1;
			}();
			t.bladeCards = (bladeCardsFromEnvironment >= 0 ? bladeCardsFromEnvironment
				: getShadingSettings().grassFarCards) != 0;
			// Roadmap M3: the Grass sun glow setting; OURCRAFT_GRASS_SUN_GLOW=0|1
			// holds it for test runs.
			static const int sunGlowFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_SUN_GLOW");
				return env ? std::atoi(env) : -1;
			}();
			t.bladeLight = (sunGlowFromEnvironment >= 0 ? sunGlowFromEnvironment
				: getShadingSettings().grassSunGlow) != 0;
			// Roadmap M8: the Grass bands setting (1 curved blades near and
			// the far cards beyond, 0 blades for every tuft out to the old
			// hand-over); OURCRAFT_GRASS_BANDS=0|1 holds it for test runs,
			// OURCRAFT_GRASS_BAND_SPLIT=from,to moves the hand-over (blocks).
			static const int bandsFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_BANDS");
				return env ? std::atoi(env) : -1;
			}();
			t.bands = (bandsFromEnvironment >= 0 ? bandsFromEnvironment : getShadingSettings().grassBands) != 0;
			static const glm::vec2 splitFromEnvironment = []()
			{
				glm::vec2 v(-1.f);
				if (const char *env = std::getenv("OURCRAFT_GRASS_BAND_SPLIT")) { std::sscanf(env, "%f,%f", &v.x, &v.y); }
				return v;
			}();
			if (splitFromEnvironment.y > 0.f) { t.bandFrom = splitFromEnvironment.x; t.bandTo = splitFromEnvironment.y; }
			// The Grass blade count setting (1 steady, 0 fewer far);
			// OURCRAFT_GRASS_STEADY=0|1 holds it for test runs.
			static const int steadyFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_STEADY");
				return env ? std::atoi(env) : -1;
			}();
			t.steadyBlades = (steadyFromEnvironment >= 0 ? steadyFromEnvironment
				: getShadingSettings().grassSteadyBlades) != 0;
			// The Grass painted far setting; OURCRAFT_GRASS_FAR_PAINT=0|1
			// holds it for test runs.
			static const int farPaintFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_FAR_PAINT");
				return env ? std::atoi(env) : -1;
			}();
			t.farPaint = (farPaintFromEnvironment >= 0 ? farPaintFromEnvironment
				: getShadingSettings().grassFarPaint) != 0;
			// The Grass turf setting; OURCRAFT_GRASS_TURF=0|1 holds it for
			// test runs.
			static const int turfFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_TURF");
				return env ? std::atoi(env) : -1;
			}();
			t.turf = (turfFromEnvironment >= 0 ? turfFromEnvironment : getShadingSettings().grassTurf) != 0;
			t.turfThin = turfThinSetting();
			t.farTurfSteps = farTurfStepsSetting();
			t.farCardThick = farCardThickSetting();
			t.farCardMatched = farCardMatchedSetting();
			t.groundFade = groundFadeSetting();
			// The PSX pixels setting (1 averaged, 0 one sample);
			// OURCRAFT_PSX_AVERAGE=0|1 holds it for test runs.
			static const int psxAverageFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_PSX_AVERAGE");
				return env ? std::atoi(env) : -1;
			}();
			t.psxAverage = (psxAverageFromEnvironment >= 0 ? psxAverageFromEnvironment
				: getShadingSettings().psxAverage) != 0;
			// The Temporal AA setting; OURCRAFT_TAA=0|1 holds it for test runs.
			static const int taaFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_TAA");
				return env ? std::atoi(env) : -1;
			}();
			t.taa = (taaFromEnvironment >= 0 ? taaFromEnvironment : getShadingSettings().taa) != 0;
			// The Depth of field setting; OURCRAFT_DOF=0|1 holds it for test runs.
			static const int dofFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_DOF");
				return env ? std::atoi(env) : -1;
			}();
			t.dof = (dofFromEnvironment >= 0 ? dofFromEnvironment : getShadingSettings().depthOfField) != 0;
			// The Grass style setting: 0 the low-poly mesh clump through the
			// bush's path (roadmap M0), 1 curved blades in place of the bush
			// everywhere (G3), 2 the card bush. OURCRAFT_GRASS_STYLE=0|1|2
			// holds it for test runs.
			static const int styleFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_STYLE");
				return env ? std::atoi(env) : -1;
			}();
			const int style = styleFromEnvironment >= 0 ? styleFromEnvironment : getShadingSettings().grassStyle;
			if (style == 1)
			{
				t.bushBands = 0;
				t.bladeBands = 7;
				t.curvedBlades = true;
			}
			t.lowPolyClump = style == 0;
			// OURCRAFT_GRASS_REACH=<blocks> holds the reach for test runs.
			static const float reachFromEnvironment = []()
			{
				const char *env = std::getenv("OURCRAFT_GRASS_REACH");
				return env ? (float)std::atof(env) : -1.f;
			}();
			renderer.grassRadius = reachFromEnvironment > 0.f ? reachFromEnvironment : grassReachBlocks();
		}
		wgpuWorld::setGrassTechniques(t);
	}
	wgpuWorld::setGrassFragmentCounting(b.on && b.countFragments);
}

void handleKeys()
{
	Bench &b = bench();
	if (b.sheet.active || b.bookmarks.empty()) { return; }
	if (platform::isKeyPressedOn(platform::Button::F7))
	{
		const bool back = platform::isKeyHeld(platform::Button::LeftShift);
		holdBookmark(b.bookmark < 0 ? (back ? -1 : 0) : b.bookmark + (back ? -1 : 1));
	}
	if (platform::isKeyPressedOn(platform::Button::F8)) { b.holdCamera = false; }
}

bool heldCamera(glm::dvec3 &eye, float &yawDegrees, float &pitchDegrees)
{
	const Bench &b = bench();
	if (!b.on || !b.holdCamera || b.bookmark < 0 || b.bookmark >= (int)b.bookmarks.size()) { return false; }
	const Bookmark &m = b.bookmarks[b.bookmark];
	eye = m.eye;
	yawDegrees = m.yaw;
	pitchDegrees = m.pitch;
	return true;
}

bool heldDayTime(float &dayTime)
{
	const Bench &b = bench();
	if (!b.on) { return false; }
	dayTime = b.dayTime;
	return true;
}

bool heldWeather(int &weather)
{
	if (!bench().on) { return false; }
	weather = weatherClear;
	return true;
}

bool &windowOpen() { return bench().window; }

void handlePanelKey()
{
	if (platform::isKeyReleased(platform::Button::F5)) { bench().window = !bench().window; }
}

bool panelOpen() { return bench().window && !bench().sheet.active; }

void closePanel() { bench().window = false; }

bool sheetRunning() { return bench().sheet.active; }

bool wantsQuit() { return bench().quit; }

// A section's title over a line (ImGui's SeparatorText is newer than ours).
static void heading(const char *text)
{
	ImGui::Spacing();
	ImGui::TextUnformatted(text);
	ImGui::Separator();
}

// The far cards' live tuning (wgpuWorld::FarCardTune, 2026-12-01): the
// far cards from 30 to 67 blocks against the tall grass's blades. Each
// control starts at the game's own look; Copy puts the values on the
// clipboard (and in the log) to be made the defaults.
static void farCardsSection(Renderer &renderer)
{
	wgpuWorld::FarCardTune &f = wgpuWorld::farCardTune();
	if (!ImGui::CollapsingHeader("Far cards (live tuning)", ImGuiTreeNodeFlags_DefaultOpen)) { return; }
	ImGui::PushItemWidth(200);
	const char *biomes[3] = {"green", "dry", "snowy"};
	ImGui::TextDisabled("Colour, on top of Far card colour");
	for (int k = 0; k < 3; k++)
	{
		ImGui::PushID(k);
		ImGui::SliderFloat("##bright", &f.brightness[k], 0.3f, 2.5f, "brightness %.2f");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(170);
		ImGui::SliderFloat("##sat", &f.saturation[k], 0.f, 2.f, "saturation %.2f");
		ImGui::SameLine();
		ImGui::TextUnformatted(biomes[k]);
		ImGui::PopID();
	}
	ImGui::SliderFloat("Sun on the cards", &f.light, 0.f, 1.5f, "%.2f (1: as before)");

	ImGui::TextDisabled("Tall grass: blades near, cards far");
	if (ImGui::Checkbox("Tune the hand-over", &f.handOver) && f.handOver)
	{
		const float r = renderer.grassRadius;
		f.cardsFrom = f.bladesFrom = r * 0.62f;
		f.cardsTo = f.bladesTo = r * 0.95f;
	}
	if (f.handOver)
	{
		ImGui::DragFloatRange2("Cards come in", &f.cardsFrom, &f.cardsTo, 0.2f, 0.f, 96.f, "%.1f", "to %.1f blocks");
		ImGui::DragFloatRange2("Blades go", &f.bladesFrom, &f.bladesTo, 0.2f, 0.f, 96.f, "%.1f", "to %.1f blocks");
		ImGui::TextDisabled("  Blades stop at the reach (%.0f blocks) whatever this says.", renderer.grassRadius);
	}
	ImGui::SliderFloat("Mix (each tuft +- blocks)", &f.spread, 0.f, 16.f, "%.1f");
	if (ImGui::Checkbox("Tune the cards' fade out", &f.fadeOut) && f.fadeOut)
	{
		const glm::vec2 fade = wgpuWorld::grassFarCardsFade();
		f.fadeFrom = fade.x;
		f.fadeTo = fade.y;
	}
	if (f.fadeOut)
	{
		ImGui::DragFloatRange2("Cards fade out", &f.fadeFrom, &f.fadeTo, 0.2f, 0.f, 128.f, "%.1f", "to %.1f blocks");
	}
	for (int k = 0; k < 3; k++)
	{
		char label[64];
		std::snprintf(label, sizeof(label), "Blades kept, %s tall grass", biomes[k]);
		ImGui::SliderFloat(label, &f.bladeDensity[k], 0.f, 1.f, "%.2f");
	}

	ImGui::TextDisabled("Cards");
	const int loaded = std::max(wgpuWorld::farCardsLoaded(), 1);
	ImGui::SliderInt("Cards a tuft", &f.cards, 1, loaded);
	ImGui::SliderFloat("Card width", &f.width, 0.5f, 2.f, "%.2f");
	ImGui::SliderFloat("Card height", &f.height, 0.5f, 2.f, "%.2f");

	if (ImGui::Button("Copy values"))
	{
		std::ostringstream o;
		o.setf(std::ios::fixed);
		o.precision(2);
		o << "far cards tune:";
		for (int k = 0; k < 3; k++)
		{
			o << " " << biomes[k] << " brightness " << f.brightness[k] << " saturation " << f.saturation[k]
				<< " blades kept " << f.bladeDensity[k] << ";";
		}
		o << " sun " << f.light << "; mix " << f.spread << ";";
		if (f.handOver)
		{
			o << " cards in " << f.cardsFrom << "-" << f.cardsTo << ", blades go " << f.bladesFrom << "-" << f.bladesTo << ";";
		}
		if (f.fadeOut) { o << " fade out " << f.fadeFrom << "-" << f.fadeTo << ";"; }
		o << " cards " << f.cards << " width " << f.width << " height " << f.height << "; reach "
			<< renderer.grassRadius;
		ImGui::SetClipboardText(o.str().c_str());
		std::cout << o.str() << "\n";
	}
	ImGui::SameLine();
	if (ImGui::Button("Reset")) { f = wgpuWorld::FarCardTune(); }
	ImGui::PopItemWidth();
}

void panel(Renderer &renderer)
{
	Bench &b = bench();
	if (!b.window || b.sheet.active) { return; }
	ImGui::SetNextWindowSize({600, 760}, ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Grass bench", &b.window))
	{
		ImGui::End();
		return;
	}

	ImGui::Checkbox("Bench on: hold the day time, wind, clock and bookmark", &b.on);
	ImGui::SameLine();
	if (ImGui::Button("Back to my settings")) { backToMySettings(renderer); }
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("Undoes the presets: the bench off, your grass settings and the renderer's grass\n"
			"values as the game started. The Far cards sliders keep their values (their own Reset).");
	}

	// Presets.
	heading("Presets");
	static int chosen = 0;
	chosen = std::clamp(chosen, 0, std::max(0, (int)b.presets.size() - 1));
	if (!b.presets.empty())
	{
		ImGui::SetNextItemWidth(200);
		if (ImGui::BeginCombo("##preset", b.presets[chosen].name.c_str()))
		{
			for (int i = 0; i < (int)b.presets.size(); i++)
			{
				if (ImGui::Selectable(b.presets[i].name.c_str(), i == chosen)) { chosen = i; }
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		if (ImGui::Button("Apply")) { applyPreset(chosen, renderer); }
		ImGui::SameLine();
		if (ImGui::Button("Delete") && b.presets.size() > 1)
		{
			b.presets.erase(b.presets.begin() + chosen);
			b.message = saveFile() ? "Deleted; saved " + b.path : "Could not write " + b.path;
		}
	}
	ImGui::SetNextItemWidth(200);
	ImGui::InputTextWithHint("##saveName", "name", b.saveName, sizeof(b.saveName));
	ImGui::SameLine();
	if (ImGui::Button("Save current") && b.saveName[0])
	{
		const Preset p = capture(renderer, b.saveName);
		const int at = findPreset(p.name);
		if (at >= 0) { b.presets[at] = p; chosen = at; } else { b.presets.push_back(p); chosen = (int)b.presets.size() - 1; }
		b.current.name = p.name;
		b.message = saveFile() ? "Saved " + p.name + " to " + b.path : "Could not write " + b.path;
	}
	ImGui::SameLine();
	if (ImGui::Button("Reload file")) { load(); b.message = "Reloaded " + b.path; }
	if (!b.message.empty()) { ImGui::TextDisabled("%s", b.message.c_str()); }

	// The switches held, and the renderer's own.
	farCardsSection(renderer);

	heading("Switches");
	ImGui::TextDisabled("Held while the bench is on; last applied: %s",
		b.current.name.empty() ? "(none)" : b.current.name.c_str());
	bool grass = b.current.grass != 0, still = b.current.still != 0;
	ImGui::Checkbox("Grass", &grass);
	ImGui::SameLine();
	ImGui::Checkbox("Still", &still);
	b.current.grass = grass; b.current.still = still;
	// Roadmap G1: the techniques, and each one's bands.
	auto bands = [](const char *label, int &mask)
	{
		ImGui::TextUnformatted(label);
		ImGui::PushID(label);
		const char *names[3] = {"near", "middle", "far"};
		for (int band = 0; band < 3; band++)
		{
			ImGui::SameLine();
			bool on = mask >= 0 && ((mask >> band) & 1);
			if (ImGui::Checkbox(names[band], &on))
			{
				if (mask < 0) { mask = 0; }
				mask = on ? (mask | (1 << band)) : (mask & ~(1 << band));
			}
		}
		ImGui::PopID();
	};
	bands("Card bush:", b.current.bushBands);
	bands("Blades:   ", b.current.bladeBands);
	ImGui::SameLine();
	{
		bool fallback = b.current.bladeBands < 0;
		if (ImGui::Checkbox("where no bush", &fallback)) { b.current.bladeBands = fallback ? -1 : 0; }
	}
	auto flag = [](const char *label, int &value)
	{
		bool on = value != 0;
		if (ImGui::Checkbox(label, &on)) { value = on ? 1 : 0; }
	};
	flag("Ground tint", b.current.groundTint);
	ImGui::SameLine();
	flag("Root fade", b.current.rootFade);
	ImGui::SameLine();
	flag("Ground shade", b.current.groundShade);
	flag("Tuft jitter", b.current.tuftJitter);
	ImGui::SameLine();
	flag("Far cards", b.current.farCards);
	ImGui::SameLine();
	flag("Far recolour", b.current.farRecolour);
	flag("Trim far tufts (P2)", b.current.trimTufts);
	flag("Bare tops' copies four far out (P5)", b.current.wideCopies);
	flag("Grass shadows", b.current.grassShadows);
	flag("Grass sway (F6)", b.current.sway);
	flag("Curved blades (G3)", b.current.curved);
	flag("Low-poly clump in the bush's place (M0)", b.current.clump);
	flag("Blade colour root to tip (M1)", b.current.bladeColour);
	flag("Blade kinds from Blender (M2)", b.current.bladeShapes);
	flag("Sun through the blades, sheen (M3)", b.current.bladeLight);
	flag("Ground shade by the clumps (M5)", b.current.clumpShade);
	flag("Flowers and seed heads (M6)", b.current.flowers);
	flag("Far cards from the blades (M7)", b.current.bladeCards);
	flag("Bands: blades near, cards beyond (M8)", b.current.bands);
	flag("Steady blade count (none grow in)", b.current.steady);
	flag("Far grass painted on the ground", b.current.farPaint);
	flag("Turf to the horizon", b.current.turf);
	flag("PSX cells averaged (not the middle pixel)", b.current.psxAverage);
	flag("Temporal anti-aliasing", b.current.taa);
	flag("Depth of field", b.current.dof);
	if (b.current.bands)
	{
		ImGui::SliderFloat("Tufts' hand-over from", &b.current.bandFrom, 0.f, 48.f, "%.1f blocks");
		ImGui::SliderFloat("Tufts' hand-over to", &b.current.bandTo, 0.f, 48.f, "%.1f blocks");
	}
	ImGui::PushItemWidth(200);
	ImGui::SliderFloat("Wind", &b.current.wind, 0, 1);
	{
		int prepass = b.current.prepass + 1;
		if (ImGui::Combo("Depth prepass", &prepass, "as it is\0off\0on\0")) { b.current.prepass = prepass - 1; }
		if (b.current.prepass >= 0 && b.on) { renderer.zprepass = b.current.prepass != 0; }
	}
	ImGui::SliderFloat("Reach", &renderer.grassRadius, 4, 48);
	ImGui::SliderFloat("Density", &renderer.grassDensity, 0, 1);
	ImGui::SliderFloat("Short grass clumps", &renderer.grassClumps, 0, 1);
	ImGui::SliderInt("Shell layers", &renderer.shells.count, 0, 64);
	{
		// The world's settings, held over the player's (never saved to the
		// player's settings file).
		int viewDistance = std::max(b.current.viewDistance, 0);
		if (ImGui::SliderInt("View distance (0: the player's)", &viewDistance, 0, 50))
		{
			b.current.viewDistance = viewDistance > 0 ? viewDistance : -1;
		}
		int lod = b.current.lodStrength + 1;
		if (ImGui::Combo("LOD strength", &lod, "the player's\0off\0" "1\0" "2\0" "3\0" "4\0" "5\0"))
		{
			b.current.lodStrength = lod - 1;
		}
		int detail = b.current.grassDetail + 1;
		if (ImGui::Combo("Grass detail", &detail, "the player's\0low\0medium\0high\0ultra\0"))
		{
			b.current.grassDetail = detail - 1;
		}
		const wgpuWorld::SceneCounts scene = wgpuWorld::sceneCounts();
		ImGui::TextDisabled("In effect: view %d, LOD %d, detail %s; %llu chunks, %s opaque faces",
			viewDistanceInEffect(), lodStrengthInEffect(), grassDetailName(grassDetailInEffect()),
			(unsigned long long)scene.visibleChunks, shortCount((double)scene.opaqueFaces).c_str());
		ImGui::TextDisabled("  of them %s in half-detail chunks; %s far tuft faces left out",
			shortCount((double)scene.halfDetailFaces).c_str(), shortCount((double)scene.tuftFacesTrimmed).c_str());
	}
	ImGui::PopItemWidth();

	// Bookmarks.
	heading("Bookmarks (F7 next, Shift+F7 back, F8 let go)");
	for (int i = 0; i < (int)b.bookmarks.size(); i++)
	{
		if (i) { ImGui::SameLine(); }
		const bool held = b.holdCamera && b.bookmark == i;
		if (held) { ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.3f, 1.f)); }
		if (ImGui::Button(b.bookmarks[i].name.c_str())) { holdBookmark(i); }
		if (held) { ImGui::PopStyleColor(); }
	}
	ImGui::SameLine();
	if (ImGui::Button("Let go")) { b.holdCamera = false; }
	ImGui::SetNextItemWidth(200);
	ImGui::SliderFloat("Day time (0.25 noon)", &b.dayTime, 0, 1);

	// Measuring.
	heading("GPU time");
	ImGui::Checkbox("Timestamps", &b.timing);
	ImGui::SameLine();
	ImGui::Checkbox("Grass in its own pass", &b.ownPass);
	ImGui::SameLine();
	ImGui::Checkbox("Count fragments", &b.countFragments);
	if (!wgpuWorld::gpuTimingAvailable())
	{
		ImGui::TextDisabled("No timestamps yet (or the device has no TimestampQuery).");
	}
	static int window = 120;
	ImGui::SetNextItemWidth(120);
	ImGui::SliderInt("Readings averaged", &window, 1, 120);
	ImGui::SameLine();
	if (ImGui::Button("Reset")) { wgpuWorld::resetGpuTimes(); }
	ImGui::SameLine();
	if (ImGui::Button("Mark")) { b.mark = wgpuWorld::gpuPassTimes(window); }
	const std::vector<wgpuWorld::GpuPassTime> times = wgpuWorld::gpuPassTimes(window);
	if (ImGui::BeginTable("gpuTimes", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit))
	{
		ImGui::TableSetupColumn("pass");
		ImGui::TableSetupColumn("last");
		ImGui::TableSetupColumn("mean ms");
		ImGui::TableSetupColumn("+-");
		ImGui::TableSetupColumn("n");
		ImGui::TableSetupColumn("- mark");
		ImGui::TableHeadersRow();
		for (const auto &t : times)
		{
			if (!t.samples) { continue; }
			ImGui::TableNextRow();
			ImGui::TableNextColumn(); ImGui::TextUnformatted(t.name);
			ImGui::TableNextColumn(); ImGui::Text("%.3f", t.last);
			ImGui::TableNextColumn(); ImGui::Text("%.3f", t.mean);
			ImGui::TableNextColumn(); ImGui::Text("%.3f", t.spread);
			ImGui::TableNextColumn(); ImGui::Text("%d", t.samples);
			ImGui::TableNextColumn();
			if (const auto *m = findTime(b.mark, t.name)) { ImGui::Text("%+.3f", t.mean - m->mean); }
		}
		ImGui::EndTable();
	}
	ImGui::TextDisabled("A pass's time is what it adds: its end less the later of its start and the end before it.");
	ImGui::TextDisabled("%llu readings; %.4f ns a tick.", (unsigned long long)wgpuWorld::gpuTimingReadings(),
		wgpuWorld::gpuTimestampNsPerTick());

	heading("Grass counts (last frame)");
	const wgpuWorld::GrassCounts c = wgpuWorld::grassCounts();
	ImGui::Text("cells: %llu tufts, %llu bare tops", (unsigned long long)c.tuftCells, (unsigned long long)c.bareCells);
	ImGui::Text("instances %s, triangles %s, %llu draws", shortCount((double)c.instances).c_str(),
		shortCount((double)c.triangles).c_str(), (unsigned long long)c.draws);
	if (c.fragmentsCounted)
	{
		ImGui::Text("fragments %s, on top %s (%.1f layers a covered pixel)", shortCount(c.fragmentsShaded).c_str(),
			shortCount(c.fragmentsOnTop).c_str(), c.fragmentsOnTop ? (double)c.fragmentsShaded / c.fragmentsOnTop : 0.0);
	}
	else { ImGui::TextDisabled("fragments: not counted (bench on, Count fragments)"); }

	heading("Contact sheet");
	if (ImGui::Button("Every preset from every bookmark"))
	{
		startSheet("all");
		b.sheet.phase = 1; // the world is already here
	}
	ImGui::TextDisabled("Writes %s (and a .tsv) in the working directory.", b.sheet.out.c_str());

	ImGui::End();
}

}
