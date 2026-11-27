#pragma once
#include <glm/vec3.hpp>

struct ShadingSettings;
namespace wgpuWorld { struct Lighting; }

// Color correction (after AcerolaFX's Color Correct, MIT, Garrett Gunnell):
// exposure, brightness, contrast about a midpoint, white balance, a color
// filter, on the HDR picture before the tone mapper (post.wgsl's
// colorCorrect), with AcerolaFX's sharpening, chromatic aberration and film
// grain after it. The values are in ShadingSettings (cc*, sharpen,
// chromaticAberration, filmGrain), saved with the render settings.
//
// Exposure, brightness, contrast and its midpoint, and the look's contrast,
// toe, shoulder, lift, gamma and gain each have a value per color channel
// (2026-11-25), linked into one slider by default; the sharpening goes by
// the distance from the camera (sharpen near and far).
//
// Then the look (2026-11-25): a colorist's grade on the display picture
// after the tone mapper (post.wgsl's gradeLook): a contrast curve (toe and
// shoulder), lift, gamma and gain, a hue for each of the shadows, midtones
// and highlights, and saturation; plus a warmth and tint added to the white
// balance. Named presets set the look in one click (docs/colorGrading.md
// explains each control and preset). Also (2026-11-25, after a colorist's
// Resolve recipe, the Dense film preset): a color boost (the saturation of
// dull colors only), a pop color (one hue more saturated, Resolve's Hue vs
// Sat), density (saturated colors darker, as on film), the print film
// curve, halation, hue curves (hue vs hue, saturation and brightness at
// eight hues), and the film grain by tone (shadows, midtones, highlights)
// and size. The pop colors (three since 2026-11-26) and hue curves judge
// far pixels' hue with the distance haze taken out and change the color
// under it (See through haze, on by default).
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

	// The look's presets: Neutral (0, nothing) first. Applying one sets the
	// look's values (ShadingSettings' grade*) and gradePreset; the balance,
	// the tone mapper and the lens stay as the player has them.
	int presetCount();
	const char *presetName(int preset);
	void applyPreset(ShadingSettings &s, int preset);
	// The preset whose values the look has now, or -1 when it is changed.
	int matchingPreset(const ShadingSettings &s);

	// The look's uniforms from the settings (identity at the defaults).
	void gradeUniforms(const ShadingSettings &s, wgpuWorld::Lighting &lighting);

	// For scripted look shots: OURCRAFT_CC="exposure=1.2,temperature=0.5,..."
	// sets these over `s` (a copy; the player's settings are never touched).
	// Names: on, exposure, brightness, contrast, midpoint, temperature, tint,
	// filterR, filterG, filterB, filterIntensity, saturation, aberration,
	// grain, vignette, tonemapper (0..4); the sharpening: sharpen (near and
	// far alike), sharpenNear, sharpenFar, sharpenNearDistance,
	// sharpenFarDistance; the look's: preset (a number, applied where it is
	// in the list, so put it first), warmth, lookTint, lookContrast, toe,
	// shoulder, shadows, midtones, highlights, shadowAmount, midtoneAmount,
	// highlightAmount, shadowR/G/B, midtoneR/G/B, highlightR/G/B (the
	// ranges' hues), lookSaturation, colorBoost, the three pop colors
	// (pop or pop1, pop2, pop3, then Amount, Width, R, G or B:
	// "popAmount=0.6", "pop2R=0.2"), density, printFilm, halation,
	// halationSize, halationThreshold, the hue curves' points hue<Color>,
	// sat<Color>, lum<Color> (Red, Orange, Yellow, Green, Cyan, Blue,
	// Purple, Magenta: "satGreen=0.6"), throughHaze (0 or 1: the pop
	// colors and hue curves see through the distance haze); the grain by
	// tone: grainShadows, grainMidtones, grainHighlights, grainSize.
	// The per-channel ones (exposure, brightness, contrast, midpoint,
	// lookContrast, toe, shoulder, shadows, midtones, highlights) set all
	// three channels by the name alone, one with R, G or B after it:
	// "contrastB=1.3", "shadowsR=0.05".
	void applyTestOverrides(ShadingSettings &s);

	// The night grade (2026-11-26): `s` (a copy) with the night's changes
	// to the grade, by `night` (0 day .. 1 full night, the night sky's
	// weight). Nothing when s.nightGrade is off. Also remembers `night` for
	// the panel's readout. OURCRAFT_CC takes nightGrade, nightSaturation,
	// nightVibrance, nightGamma, nightWarmth and nightExposure.
	void applyNightGrade(ShadingSettings &s, float night);

	// The night grade's brightness and warmth (nightExposure, nightWarmth)
	// act on the night's light, not the picture: the moon, the sky light
	// and the night sky, so torches and other block light stay as bright
	// and warm as they are. The multiplier for the night's light colours,
	// by `night`; 1 with the night grade or the grading off. Its luminance
	// is the brightness alone (the warmth only tints).
	glm::vec3 nightLightScale(const ShadingSettings &s, float night);
}
