#pragma once
#include <glm/vec3.hpp>

struct ShadingSettings;

// Color correction (after AcerolaFX's Color Correct, MIT, Garrett Gunnell):
// exposure, brightness, contrast about a midpoint, white balance, a color
// filter, on the HDR picture before the tone mapper (post.wgsl's
// colorCorrect), with AcerolaFX's sharpening, chromatic aberration and film
// grain after it. The values are in ShadingSettings (cc*, sharpen,
// chromaticAberration, filmGrain), saved with the render settings.
//
// F6 (fn+F6 on a Mac) opens an ImGui panel over the running game with these
// and the existing grading (tone mapper, saturation, vibrance, gamma, lift,
// gain, vignette). While it is open the mouse is free and the player stands
// still; F6 or Escape closes it and saves the settings.
namespace colorCorrection
{
	// The white balance as a scale in LMS cone space: temperature -1 cooler
	// .. 1 warmer, tint -1 greener .. 1 more magenta. Exactly 1 at 0, 0.
	glm::vec3 whiteBalanceScale(float temperature, float tint);

	// Once a frame: F6 opens and closes the panel.
	void handleKeys();

	// The panel is open (the gameplay frees the mouse and stops the
	// player's input while it is).
	bool panelOpen();
	void closePanel();

	// The ImGui window, once a frame while ImGui is drawing.
	void panel();

	// For scripted look shots: OURCRAFT_CC="exposure=1.2,temperature=0.5,..."
	// sets these over `s` (a copy; the player's settings are never touched).
	// Names: on, exposure, brightness, contrast, midpoint, temperature, tint,
	// filterR, filterG, filterB, filterIntensity, saturation, sharpen,
	// aberration, grain.
	void applyTestOverrides(ShadingSettings &s);
}
