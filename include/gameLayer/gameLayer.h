#pragma once
#include <glm/vec2.hpp>

bool initGame();
bool gameLogic(float deltaTime);
void closeGame();

namespace platform
{
	///sets the mouse pos relative to the window's drawing area
	void setRelMousePosition(int x, int y);

	bool isFullScreen();
	void setFullScreen(bool f);

	// The refresh rate (Hz) of the monitor the window is on; 0 if unknown.
	int getRefreshRate();

	// Roadmap F5: vsync on or off (Immediate: frames shown as soon as they
	// are done, tearing), and a frame cap the loop waits out each frame
	// (frames a second, 0 none). Cheap to call every frame.
	void setVsync(bool vsync);
	void setFrameCap(float framesPerSecond);

//gets the drawing region sizes
	glm::ivec2 getWindowSize();

	inline int getWindowSizeX() { return getWindowSize().x; }
	inline int getWindowSizeY() { return getWindowSize().y; }

///gets the mouse pos relative to the window's drawing area
	glm::ivec2 getRelMousePosition();
	// The same, unrounded: macOS moves the cursor by fractions of a pixel,
	// and the camera turns by them (Camera::rotateFPS).
	glm::dvec2 getRelMousePositionExact();

	void showMouse(bool show);
	bool isFocused();
	bool mouseMoved();

	bool writeEntireFile(const char *name, void *buffer, size_t size);
	bool readEntireFile(const char *name, void *buffer, size_t size);

	float getScroll();

};

