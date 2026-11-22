#pragma once

// Connects the GLFW window to wgpu2d's WebGPU context (docs/roadmap.md,
// milestones 1 and 3). wgpu2d owns the instance, adapter, device and frame;
// this file only knows the window: it makes the surface, pins the Metal
// layer's colorspace, and passes framebuffer sizes along.



#include <functional>
#include <string>
#include <vector>

struct GLFWwindow;

namespace wgpuWindow
{
	// Creates the instance and the window's surface, then the adapter, device
	// and surface configuration (render::wgpuInit), and prints which features
	// the port depends on. The window must be created with GLFW_NO_API.
	bool init(GLFWwindow *window);

	// Frame bracket around everything that draws. beginFrame resizes the
	// surface to the framebuffer if it changed and acquires the next texture;
	// endFrame submits and presents. Between them, wgpu2d's flushes draw.
	void beginFrame();
	void endFrame();

	// Saves this frame, as drawn (UI included), as a PNG at `path` when
	// endFrame presents it. For the game's bug snapshots (Command+F2).
	void requestScreenshot(const std::string &path);

	// Hands this frame, as drawn, to `take` (RGBA, rows top first) when
	// endFrame presents it: the grass bench's contact sheet (roadmap G0).
	void requestScreenshotPixels(std::function<void(const std::vector<unsigned char> &, int, int)> take);

	void shutdown();

	// macOS: sets the window's CAMetalLayer colorspace to sRGB so swapchain
	// values are shown as sRGB on wide-gamut displays, as OpenGL shows them.
	// No-op elsewhere. Implemented in wgpuMetalLayer.mm.
	void pinMetalLayerToSRGB(GLFWwindow *window);

	// Roadmap F1: macOS hides the menu bar and the Dock while the game is
	// the active app (they come back by themselves when it isn't), so the
	// borderless full-screen window shows over them. No-op elsewhere. Implemented in wgpuMetalLayer.mm.
	void hideMenuBarAndDock(GLFWwindow *window, bool hide);
}

