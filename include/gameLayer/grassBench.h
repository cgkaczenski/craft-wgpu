#pragma once
#include <glm/glm.hpp>

struct Renderer;

// The grass test bench (docs/roadmap.md, "Grass test bench", G0): the
// measuring every grass technique is compared by. Named presets of the grass
// settings and fixed camera bookmarks, both in resources/grassBench.txt; while
// the bench is on it holds the time of day, the wind and the animation's
// clock, the camera at its bookmark, and the preset's view distance, LOD
// strength and Grass detail over the player's (settingOverrides; the
// player's settings file is not touched). Each bookmark is for a world, and
// only the world being played's are used (roadmap P8). Its window shows each pass's GPU
// time (wgpuWorld's timestamp queries) and the grass's counts. A scripted run
// (OURCRAFT_GRASS_SHEET) renders every preset from every bookmark into one
// contact sheet, each tile with its times and counts.
//
// For scripted runs:
//   OURCRAFT_GRASS_PRESET=<name>     applies that preset at the start (the bench on)
//   OURCRAFT_GRASS_BOOKMARK=<name>   holds the camera at that bookmark (or its number, from 1,
//                                    among this world's)
//   OURCRAFT_GRASS_WORLD=<name>      the world whose bookmarks are used (default: the world's
//                                    folder; a bookmark is for any world whose name starts with
//                                    its own, so test2Tmp takes test2's)
//   OURCRAFT_GRASS_BENCH=1           opens the bench's window (with the debug windows on)
//   OURCRAFT_GRASS_SHEET=<a,b,...>   the contact sheet of those presets ("all": every one),
//                                    then quits; OURCRAFT_GRASS_SHEET_OUT=<file.png> names it
//                                    (default grassContactSheet.png, a .tsv of the numbers beside it:
//                                    every setting in effect, the frame's size, the visible chunks and
//                                    opaque faces, the grass's counts, the GPU and CPU times)
namespace grassBench
{
	// Once a frame, before the world is drawn: loads the file the first
	// time, follows the environment, runs the contact sheet and sets what
	// the bench holds on the renderer and on wgpuWorld.
	void update(Renderer &renderer);

	// F7 the next bookmark (Shift+F7 the one before), F8 lets the camera go.
	void handleKeys();

	// F5 (fn+F5 on a Mac): the Grass bench panel on and off. While it is
	// open the player stands still and the mouse is free for it, as with
	// F6's colour panel; Escape closes it too.
	void handlePanelKey();
	bool panelOpen();
	void closePanel();

	// While the camera is held: where the eye is (the feet 1.5 below) and
	// its yaw and pitch in degrees (yaw 0 toward -Z, 90 toward -X; pitch up
	// positive), as OURCRAFT_LOOK takes them.
	bool heldCamera(glm::dvec3 &eye, float &yawDegrees, float &pitchDegrees);

	// The time of day the bench holds, 0..1 (0.25 noon).
	bool heldDayTime(float &dayTime);

	// The weather the bench holds (clear), so that a tile matches the same
	// tile from another run: the world clock's weather (clock.bin) moves on
	// between runs and shifts every pixel through the light and exposure.
	// OURCRAFT_WEATHER still wins.
	bool heldWeather(int &weather);

	// The bench's ImGui window (with the debug windows), when opened from the
	// client controls or by OURCRAFT_GRASS_BENCH.
	void panel(Renderer &renderer);
	bool &windowOpen();

	// The contact sheet is being made: the HUD and the debug windows stay
	// hidden, so the tiles are the world alone.
	bool sheetRunning();
	// The contact sheet is written and the run asked to end there.
	bool wantsQuit();
}
