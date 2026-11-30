#pragma once

// Roadmap O16: a per-frame trace of the main thread, for finding where the
// slow frames of a walk go. OURCRAFT_FRAME_TRACE=<file.csv> turns it on; one
// row a frame is written to the file when the game closes. Off, every call
// here is a check of one flag.
//
// Columns: the frame, its wall-clock time (from the end of the frame before
// to the end of this one), where it was drawn from (the player's feet and
// the debug info's yaw and pitch, so a row repeats with OURCRAFT_SPAWN and
// OURCRAFT_LOOK; empty before play), the main loop's parts (Part, in ms), what
// happened in it (Count), whether the far shadow map was redrawn, and the
// GPU's time for the frame where the GPU timer read it (OURCRAFT_GPU_TIMING;
// -1 where it didn't). Last, the Marks' times and the GPU's first and last
// timestamp (gpuSpan), raw, 0 where not taken (2026-11-29, for the turning
// judder: where the frame waits).

#include <chrono>
#include <cstdint>

namespace frameTrace
{
	enum Part
	{
		acquire,        // wgpuWindow::beginFrame: waiting for the next drawable
		serverMessages, // the client's message loop (gameplayFrame's "server messages")
		lights,         // the light system
		chunkSystem,    // ChunkSystem::update: requests, bake hand-out and take-in
		upload,         // inside it: wgpuWorld::setChunkFaces and setChunkTransparentFaces
		rendering,      // Renderer::renderFromBakedData and the decal
		imgui,          // building the debug and settings windows
		present,        // wgpuWindow::endFrame: imgui's draw, submit and present
		partCount
	};

	enum Count
	{
		chunksReceived, // chunk packets from the server
		facesUploaded,  // opaque and transparent faces written to the arena
		chunksUploaded, // setChunkFaces calls
		arenaGrows,     // the face arena made bigger (a new buffer and a copy)
		chunksVisible,  // the world's visible chunks this frame
		facesDrawn,     // opaque faces drawn (the camera's pass)
		halfDetailFaces,// of those, half detail
		transparentDrawn,
		turfDrawn,      // the turf's grass tops
		drawCalls,
		countCount
	};

	// When things happened in a frame, on the steady clock (written as
	// nanoseconds since its epoch), for laying the CPU's frame beside the
	// GPU's (gpuSpan): whether the GPU waits for the CPU or the CPU for it.
	enum Mark
	{
		frameStart, // before waiting for the next drawable
		acquired,   // the drawable in hand
		submitted,  // the frame's commands handed to the GPU (wgpuEndFrame)
		presented,  // after present
		markCount
	};

	bool on();
	void mark(Mark m);
	void markAt(Mark m, std::chrono::steady_clock::time_point t);
	// The frame's first and last GPU timestamps (the GPU timer's raw ticks,
	// nanoseconds on Metal), OURCRAFT_GPU_TIMING only.
	void gpuSpan(uint64_t frame, uint64_t firstTick, uint64_t lastTick);
	void add(Part part, double ms);
	// For spans that cross scopes: the time from begin to end is added.
	void begin(Part part);
	void end(Part part);
	void count(Count what, uint64_t n = 1);
	void farRedraw(bool redrawn);
	// Where this frame was drawn from: the feet, and yaw and pitch in degrees
	// as the debug info prints them.
	void camera(double x, double y, double z, float yaw, float pitch);
	// The frame being recorded (0-based), for matching the GPU's reading.
	uint64_t frameIndex();
	void gpuFrame(uint64_t frame, double ms);
	// A GPU pass group's time in that frame (the GPU timer's groups: "opaque",
	// "shadow 0"...), a column each, named by the group (a static string).
	void gpuPass(uint64_t frame, const char *group, double ms);
	// At the end of each loop: closes this frame's row.
	void endFrame();

	struct Scope
	{
		Part part;
		std::chrono::steady_clock::time_point start;
		bool active;
		explicit Scope(Part p) : part(p), active(on())
		{
			if (active) { start = std::chrono::steady_clock::now(); }
		}
		~Scope()
		{
			if (active)
			{
				add(part, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
			}
		}
	};
}
