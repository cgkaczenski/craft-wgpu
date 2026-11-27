#include "rendering/colorCorrection.h"
#include "rendering/renderSettings.h"
#include "rendering/wgpuWorld.h"
#include "platformInput.h"

#include <glm/glm.hpp>
#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>

namespace colorCorrection
{

static bool open = false;

glm::vec3 whiteBalanceScale(float temperature, float tint)
{
	if (temperature == 0.f && tint == 0.f) { return glm::vec3(1.f); }
	// AcerolaFX's Common::WhiteBalance (Unity's): the illuminant's chromaticity
	// moved along the daylight locus by the temperature and off it by the
	// tint, then D65's white over that white, in LMS.
	const float t1 = temperature * 10.f / 6.f;
	const float t2 = tint * 10.f / 6.f;
	const float x = 0.31271f - t1 * (t1 < 0.f ? 0.1f : 0.05f);
	const float standardIlluminantY = 2.87f * x - 3.f * x * x - 0.27509507f;
	const float y = standardIlluminantY + t2 * 0.05f;
	const glm::vec3 w1(0.949237f, 1.03542f, 1.08728f);
	const float Y = 1.f;
	const float X = Y * x / y;
	const float Z = Y * (1.f - x - y) / y;
	const float L = 0.7328f * X + 0.4296f * Y - 0.1624f * Z;
	const float M = -0.7036f * X + 1.6975f * Y + 0.0061f * Z;
	const float S = 0.0030f * X + 0.0136f * Y + 0.9834f * Z;
	return w1 / glm::vec3(L, M, S);
}

// ---- The look's presets ----------------------------------------------------

namespace
{
	struct Look
	{
		const char *name;
		const char *about; // the tooltip
		float warmth, tint;
		float contrast, toe, shoulder;
		float shadows, midtones, highlights;
		glm::vec3 shadowColor; float shadowAmount;
		glm::vec3 midtoneColor; float midtoneAmount;
		glm::vec3 highlightColor; float highlightAmount;
		float saturation;
		float colorBoost = 0;
		glm::vec3 popColor = glm::vec3(1.f, 0.25f, 0.15f); float popAmount = 0; float popWidth = 50;
		float density = 0;
		float printFilm = 0, halation = 0, halationSize = 10, halationThreshold = 0.3f;
		// Hue vs saturation's eight points (red, orange, yellow, green,
		// cyan, blue, purple, magenta); flat unless a preset bends it. The
		// other two hue curves stay flat in every preset.
		float hueSat[8] = {1, 1, 1, 1, 1, 1, 1, 1};
		// Pop colors 2 and 3, off in most presets (they come as the
		// settings' defaults then); a color is used only with an amount.
		glm::vec3 pop2Color = glm::vec3(0.f); float pop2Amount = 0, pop2Width = 50;
		glm::vec3 pop3Color = glm::vec3(0.f); float pop3Amount = 0, pop3Width = 50;
	};

	// ShadingSettings' defaults for the three hues: used where a preset
	// leaves a range alone, so Neutral is the settings' defaults.
	const glm::vec3 coolHue(0.2f, 0.45f, 0.8f), goldHue(0.85f, 0.65f, 0.4f), warmHue(1.f, 0.7f, 0.35f);

	const Look looks[] =
	{
		{"Neutral", "No look: the picture as the balance and the tone mapper leave it.",
			0, 0,  0, 0, 0,  0, 0, 0,
			coolHue, 0,  goldHue, 0,  warmHue, 0,  1},
		{"Warm afternoon", "Golden late sun: warmer white balance, gold in the highlights\n"
			"and mid tones, a little brighter and richer.",
			0.2f, 0.02f,  0.1f, 0, 0.15f,  0.01f, 0.08f, 0,
			{0.6f, 0.4f, 0.3f}, 0.06f,  {1.f, 0.75f, 0.4f}, 0.1f,  {1.f, 0.7f, 0.35f}, 0.12f,  1.12f},
		{"Cool morning", "Early, fresh and a little hazy: cooler white balance, blue in\n"
			"the shadows, softer contrast, lifted blacks, less color.",
			-0.15f, 0.02f,  -0.1f, -0.2f, 0,  0.03f, 0.05f, -0.03f,
			{0.3f, 0.45f, 1.f}, 0.12f,  {0.5f, 0.75f, 0.9f}, 0.04f,  {0.6f, 0.85f, 1.f}, 0.06f,  0.9f},
		{"Filmic teal-orange", "The blockbuster look: teal shadows against orange highlights\n"
			"(complementary colors), with more contrast.",
			0.08f, 0,  0.3f, 0.1f, 0,  0, 0, 0,
			{0.f, 0.55f, 0.6f}, 0.3f,  {1.f, 0.6f, 0.3f}, 0.12f,  {1.f, 0.6f, 0.25f}, 0.3f,  1.1f},
		{"Faded matte", "Old print or instant film: blacks lifted to grey, whites\n"
			"dimmed, soft contrast, muted color.",
			0.05f, 0,  -0.15f, -0.6f, -0.3f,  0.08f, 0.05f, -0.08f,
			{0.35f, 0.55f, 0.55f}, 0.12f,  goldHue, 0,  {1.f, 0.85f, 0.6f}, 0.1f,  0.72f},
		{"Moody", "Dark and heavy: little color, deep blue-green shadows, darker\n"
			"mid tones, more contrast, highlights held back.",
			-0.1f, 0,  0.25f, 0.4f, -0.2f,  -0.01f, -0.2f, -0.05f,
			{0.15f, 0.4f, 0.55f}, 0.25f,  {0.4f, 0.55f, 0.55f}, 0.08f,  {0.8f, 0.9f, 1.f}, 0.08f,  0.55f},
		{"Vivid", "Bright and saturated: more color and contrast, slightly\n"
			"brighter mid tones.",
			0.05f, 0,  0.3f, 0.1f, 0.15f,  0, 0.08f, 0.03f,
			coolHue, 0,  goldHue, 0,  warmHue, 0,  1.35f},
		{"Black and white", "No color, with a stronger S-curve for punch.",
			0, 0,  0.35f, 0.15f, 0.1f,  0, 0, 0,
			coolHue, 0,  goldHue, 0,  warmHue, 0,  0},
		// A colorist's recipe for rich, dense color and a 35 mm look
		// (docs/colorGrading.md, "Rich, dense film"): highlights pulled
		// down, mid tones lifted back up, black a touch lower and the
		// shadows deeper, dull colors muted, one hue left to pop.
		{"Dense film", "Rich, dense 35 mm color: highlights held down, mid tones lifted,\n"
			"black a touch lower and deeper shadows; dull colors muted while warm\n"
			"reds and oranges pop; print film's curve and a red halation around\n"
			"bright edges. For the full recipe add Film grain 0.4 with\n"
			"its shadows and highlights up and midtones down (Lens and finish).",
			0.05f, 0,  0, 0.4f, -0.25f,  -0.03f, 0.08f, -0.05f,
			coolHue, 0,  goldHue, 0,  warmHue, 0,  0.85f,
			-0.5f,  {1.f, 0.3f, 0.12f}, 0.6f, 60.f,  0.4f,
			0.5f, 0.5f, 10.f, 0.3f},
		// 2026-11-26, found with the user on the test2 plains at noon: the
		// world muted to about half, then Hue vs saturation turns the red
		// trees, the grass, the water and the sky back up, while the dirt,
		// dry grass, sand and stone stay quiet; a little contrast, and
		// density for richer strong colors. The three pop colors are the
		// user's own saved ones the look was found on: pink-red on the
		// leaves (346 degrees), yellow-green on the grass (80), a little
		// blue.
		{"Muted, vivid accents", "A quiet, muted world with a few strong colors: the red trees,\n"
			"green grass, blue sky and water stay vivid while dirt, dry grass,\n"
			"sand and stone go a soft grey-brown (Hue vs saturation does it).",
			0, 0,  0.12f, 0, 0,  0, 0, 0,
			coolHue, 0,  goldHue, 0,  warmHue, 0,  0.45f,
			0,  {1.f, 0.15f, 0.367f}, 0.7f, 50.f,  0.25f,
			0, 0, 10.f, 0.3f,
			{2.f, 0.8f, 1.f, 2.f, 2.f, 1.6f, 1.f, 1.6f},
			{0.2f, 0.5f, 1.f}, 0.19f, 50.f,
			{0.756f, 1.f, 0.3f}, 1.f, 50.f},
	};
	constexpr int lookCount = sizeof(looks) / sizeof(looks[0]);

	bool near(float a, float b) { return std::abs(a - b) < 0.0005f; }

	// A per-channel setting matches a preset's single value when all three
	// channels do.
	bool near(glm::vec3 a, float b) { return near(a.r, b) && near(a.g, b) && near(a.b, b); }

	// A range's hue counts only while its amount is above 0.
	bool sameRange(glm::vec3 c1, float a1, glm::vec3 c2, float a2)
	{
		if (!near(a1, a2)) { return false; }
		if (a1 <= 0.f) { return true; }
		return near(c1.r, c2.r) && near(c1.g, c2.g) && near(c1.b, c2.b);
	}

	bool flatCurve(const float points[8], float neutral);

	bool sameLook(const ShadingSettings &s, const Look &b)
	{
		// Each pop color as the preset has it (a color and width count only
		// with an amount).
		auto samePopAt = [&](int i, glm::vec3 color, float amount, float width)
		{
			return near(s.gradePopAmount[i], amount) && (amount <= 0.f
				|| (near(s.gradePopWidth[i], width) && near(s.gradePopColor[i].r, color.r)
					&& near(s.gradePopColor[i].g, color.g) && near(s.gradePopColor[i].b, color.b)));
		};
		const bool samePop = samePopAt(0, b.popColor, b.popAmount, b.popWidth)
			&& samePopAt(1, b.pop2Color, b.pop2Amount, b.pop2Width)
			&& samePopAt(2, b.pop3Color, b.pop3Amount, b.pop3Width);
		const bool sameHalation = near(s.gradeHalation, b.halation)
			&& (b.halation <= 0.f || (near(s.gradeHalationSize, b.halationSize)
				&& near(s.gradeHalationThreshold, b.halationThreshold)));
		// No preset bends Hue vs hue or Hue vs luminance; Hue vs saturation
		// is the preset's own (flat in most).
		bool sameSat = true;
		for (int i = 0; i < 8; i++) { sameSat = sameSat && near(s.gradeHueSat[i], b.hueSat[i]); }
		const bool flat = flatCurve(s.gradeHueShift, 0.f) && sameSat && flatCurve(s.gradeHueLum, 0.f);
		return flat && samePop && sameHalation && near(s.gradePrintFilm, b.printFilm)
			&& near(s.gradeColorBoost, b.colorBoost) && near(s.gradeDensity, b.density) && near(s.gradeWarmth, b.warmth) && near(s.gradeTint, b.tint) && near(s.gradeContrast, b.contrast)
			&& near(s.gradeToe, b.toe) && near(s.gradeShoulder, b.shoulder) && near(s.gradeShadows, b.shadows)
			&& near(s.gradeMidtones, b.midtones) && near(s.gradeHighlights, b.highlights)
			&& sameRange(s.gradeShadowColor, s.gradeShadowAmount, b.shadowColor, b.shadowAmount)
			&& sameRange(s.gradeMidtoneColor, s.gradeMidtoneAmount, b.midtoneColor, b.midtoneAmount)
			&& sameRange(s.gradeHighlightColor, s.gradeHighlightAmount, b.highlightColor, b.highlightAmount)
			&& near(s.gradeSaturation, b.saturation);
	}

	// A hue as a push with no brightness of its own (luma 0), of length 1,
	// times `scale`; nothing for a grey.
	glm::vec3 huePush(glm::vec3 color, float scale)
	{
		const glm::vec3 weights(0.2126f, 0.7152f, 0.0722f);
		const glm::vec3 chroma = color - glm::dot(color, weights);
		const float length = glm::length(chroma);
		if (length < 1e-4f || scale <= 0.f) { return glm::vec3(0.f); }
		return chroma / length * scale;
	}

	// A color's hue as a direction, as post.wgsl's hueDirection: red along
	// x, green 120 degrees on, blue 240.
	glm::vec2 hueDirection(glm::vec3 c)
	{
		return glm::vec2(c.r - 0.5f * (c.g + c.b), 0.8660254f * (c.g - c.b));
	}

	// The hue curves' eight points (degrees on that wheel) and their names.
	const float hueCurveHues[9] = {0, 30, 60, 120, 180, 240, 270, 300, 360};
	const char *hueCurveNames[8] = {"red", "orange", "yellow", "green", "cyan", "blue", "purple", "magenta"};

	// A curve's value at `hue` (degrees): Catmull-Rom through the eight
	// points, around the wheel; the same as post.wgsl's hueCurveAt.
	float hueCurveAt(const float points[8], float hue)
	{
		hue = std::fmod(std::fmod(hue, 360.f) + 360.f, 360.f);
		int i = 0;
		for (int j = 1; j < 8; j++) { if (hue >= hueCurveHues[j]) { i = j; } }
		const float t = glm::clamp((hue - hueCurveHues[i]) / (hueCurveHues[i + 1] - hueCurveHues[i]), 0.f, 1.f);
		const float p0 = points[(i + 7) % 8], p1 = points[i], p2 = points[(i + 1) % 8], p3 = points[(i + 2) % 8];
		return 0.5f * (2.f * p1 + (p2 - p0) * t + (2.f * p0 - 5.f * p1 + 4.f * p2 - p3) * t * t
			+ (3.f * p1 - p0 - 3.f * p2 + p3) * t * t * t);
	}

	bool flatCurve(const float points[8], float neutral)
	{
		for (int i = 0; i < 8; i++) { if (!near(points[i], neutral)) { return false; } }
		return true;
	}

	void flattenCurves(ShadingSettings &s)
	{
		for (int i = 0; i < 8; i++) { s.gradeHueShift[i] = 0; s.gradeHueSat[i] = 1; s.gradeHueLum[i] = 0; }
	}
}

int presetCount() { return lookCount; }

const char *presetName(int preset)
{
	return (preset >= 0 && preset < lookCount) ? looks[preset].name : "Custom";
}

void applyPreset(ShadingSettings &s, int preset)
{
	if (preset < 0 || preset >= lookCount) { return; }
	const Look &l = looks[preset];
	s.gradePreset = preset;
	s.gradeWarmth = l.warmth;
	s.gradeTint = l.tint;
	// The per-channel ones linked: all three channels alike.
	s.gradeContrast = glm::vec3(l.contrast);
	s.gradeToe = glm::vec3(l.toe);
	s.gradeShoulder = glm::vec3(l.shoulder);
	s.gradeShadows = glm::vec3(l.shadows);
	s.gradeMidtones = glm::vec3(l.midtones);
	s.gradeHighlights = glm::vec3(l.highlights);
	s.gradeShadowColor = l.shadowColor;
	s.gradeShadowAmount = l.shadowAmount;
	s.gradeMidtoneColor = l.midtoneColor;
	s.gradeMidtoneAmount = l.midtoneAmount;
	s.gradeHighlightColor = l.highlightColor;
	s.gradeHighlightAmount = l.highlightAmount;
	s.gradeSaturation = l.saturation;
	s.gradeColorBoost = l.colorBoost;
	// The pop colors the preset's; those it leaves off as they come.
	const ShadingSettings d;
	for (int i = 0; i < 3; i++)
	{
		s.gradePopColor[i] = d.gradePopColor[i];
		s.gradePopAmount[i] = 0;
		s.gradePopWidth[i] = d.gradePopWidth[i];
	}
	s.gradePopColor[0] = l.popColor;
	s.gradePopAmount[0] = l.popAmount;
	s.gradePopWidth[0] = l.popWidth;
	if (l.pop2Amount > 0.f) { s.gradePopColor[1] = l.pop2Color; s.gradePopAmount[1] = l.pop2Amount; s.gradePopWidth[1] = l.pop2Width; }
	if (l.pop3Amount > 0.f) { s.gradePopColor[2] = l.pop3Color; s.gradePopAmount[2] = l.pop3Amount; s.gradePopWidth[2] = l.pop3Width; }
	s.gradeDensity = l.density;
	s.gradePrintFilm = l.printFilm;
	s.gradeHalation = l.halation;
	s.gradeHalationSize = l.halationSize;
	s.gradeHalationThreshold = l.halationThreshold;
	flattenCurves(s);
	for (int i = 0; i < 8; i++) { s.gradeHueSat[i] = l.hueSat[i]; }
}

int matchingPreset(const ShadingSettings &s)
{
	// The one last chosen first, so two alike presets show the chosen one.
	if (s.gradePreset >= 0 && s.gradePreset < lookCount && sameLook(s, looks[s.gradePreset]))
	{
		return s.gradePreset;
	}
	for (int i = 0; i < lookCount; i++) { if (sameLook(s, looks[i])) { return i; } }
	return -1;
}

void gradeUniforms(const ShadingSettings &s, wgpuWorld::Lighting &lighting)
{
	// Each per channel.
	const glm::vec3 toe = glm::clamp(s.gradeToe + s.gradeContrast, glm::vec3(-1.f), glm::vec3(1.f));
	const glm::vec3 shoulder = glm::clamp(s.gradeShoulder + s.gradeContrast, glm::vec3(-1.f), glm::vec3(1.f));
	const glm::vec3 lift = glm::clamp(s.gradeShadows, glm::vec3(-0.2f), glm::vec3(0.2f));
	const glm::vec3 gammaExponent = glm::exp2(-glm::clamp(s.gradeMidtones, glm::vec3(-1.f), glm::vec3(1.f)));
	const glm::vec3 gain = glm::vec3(1.f) + glm::clamp(s.gradeHighlights, glm::vec3(-0.5f), glm::vec3(0.5f));
	const float saturation = glm::clamp(s.gradeSaturation, 0.f, 2.f);
	// At amount 1 each range's push peaks at 0.3 (of the screen's 0..1):
	// post.wgsl weighs the shadows by L(1-L)^2, at most 4/27, the midtones
	// by 2L^2(1-L), at most 8/27, the highlights by L^3, at most 1.
	const float strongest = 0.3f;
	lighting.gradeShadowTint = huePush(s.gradeShadowColor, glm::clamp(s.gradeShadowAmount, 0.f, 1.f) * strongest * 27.f / 4.f);
	lighting.gradeMidtoneTint = huePush(s.gradeMidtoneColor, glm::clamp(s.gradeMidtoneAmount, 0.f, 1.f) * strongest * 27.f / 8.f);
	lighting.gradeHighlightTint = huePush(s.gradeHighlightColor, glm::clamp(s.gradeHighlightAmount, 0.f, 1.f) * strongest);
	// The pop color: its hue's direction and half its band (none for a
	// grey swatch, which has no hue).
	const float colorBoost = glm::clamp(s.gradeColorBoost, -1.f, 1.f);
	float popAmount = 0.f; // the most of the three
	for (int i = 0; i < 3; i++)
	{
		const glm::vec2 popHue = hueDirection(glm::clamp(s.gradePopColor[i], glm::vec3(0.f), glm::vec3(1.f)));
		const float popLength = glm::length(popHue);
		const float amount = popLength > 1e-3f ? glm::clamp(s.gradePopAmount[i], 0.f, 1.f) : 0.f;
		lighting.gradePop[i] = glm::vec4(popLength > 1e-3f ? popHue / popLength : glm::vec2(1.f, 0.f),
			glm::radians(glm::clamp(s.gradePopWidth[i], 10.f, 180.f)) * 0.5f, amount * 2.f);
		popAmount = std::max(popAmount, amount);
	}
	const float density = glm::clamp(s.gradeDensity, 0.f, 1.f);
	const float printFilm = glm::clamp(s.gradePrintFilm, 0.f, 1.f);
	const float halation = glm::clamp(s.gradeHalation, 0.f, 1.f);
	lighting.gradeFilm = glm::vec4(printFilm, halation, glm::clamp(s.gradeHalationSize, 2.f, 40.f),
		glm::clamp(s.gradeHalationThreshold, 0.1f, 4.f));
	// The hue curves: hue vs hue in radians, each curve marked when it
	// isn't flat.
	for (int i = 0; i < 8; i++)
	{
		lighting.hueCurves[i / 4][i % 4] = glm::radians(glm::clamp(s.gradeHueShift[i], -60.f, 60.f));
		lighting.hueCurves[2 + i / 4][i % 4] = glm::clamp(s.gradeHueSat[i], 0.f, 2.f);
		lighting.hueCurves[4 + i / 4][i % 4] = glm::clamp(s.gradeHueLum[i], -1.f, 1.f);
	}
	const bool hueOn = !flatCurve(s.gradeHueShift, 0.f), satOn = !flatCurve(s.gradeHueSat, 1.f),
		lumOn = !flatCurve(s.gradeHueLum, 0.f);
	lighting.hueCurvesOn = glm::vec4(hueOn ? 1.f : 0.f, satOn ? 1.f : 0.f, lumOn ? 1.f : 0.f, 0.f);
	lighting.gradeThroughHaze = s.gradeThroughHaze != 0;
	const bool on = hueOn || satOn || lumOn || printFilm > 0.f || halation > 0.f || colorBoost != 0.f || popAmount > 0.f || density > 0.f || toe != glm::vec3(0.f) || shoulder != glm::vec3(0.f) || lift != glm::vec3(0.f)
		|| gammaExponent != glm::vec3(1.f) || gain != glm::vec3(1.f)
		|| saturation != 1.f || lighting.gradeShadowTint != glm::vec3(0.f)
		|| lighting.gradeMidtoneTint != glm::vec3(0.f) || lighting.gradeHighlightTint != glm::vec3(0.f);
	lighting.gradeCurve = glm::vec4(colorBoost, density, saturation, on ? 1.f : 0.f);
	lighting.gradeToe = toe;
	lighting.gradeShoulder = shoulder;
	lighting.gradeLift = lift;
	lighting.gradeGamma = gammaExponent;
	lighting.gradeGain = gain;
}

void applyTestOverrides(ShadingSettings &s)
{
	static const char *env = std::getenv("OURCRAFT_CC");
	if (!env) { return; }
	std::string list = env;
	size_t start = 0;
	while (start < list.size())
	{
		size_t end = list.find(',', start);
		if (end == std::string::npos) { end = list.size(); }
		const std::string item = list.substr(start, end - start);
		start = end + 1;
		const size_t equals = item.find('=');
		if (equals == std::string::npos) { continue; }
		const std::string name = item.substr(0, equals);
		const float value = (float)std::atof(item.c_str() + equals + 1);
		// The per-channel settings: the name alone sets all three, with R,
		// G or B after it one channel ("contrastB=1.3").
		const std::pair<const char *, glm::vec3 *> channels[] = {
			{"exposure", &s.ccExposure}, {"brightness", &s.ccBrightness}, {"contrast", &s.ccContrast},
			{"midpoint", &s.ccMidpoint}, {"lookContrast", &s.gradeContrast}, {"toe", &s.gradeToe},
			{"shoulder", &s.gradeShoulder}, {"shadows", &s.gradeShadows}, {"midtones", &s.gradeMidtones},
			{"highlights", &s.gradeHighlights}};
		bool channelSet = false;
		for (const auto &[base, setting] : channels)
		{
			if (name == base) { *setting = glm::vec3(value); channelSet = true; break; }
			if (name.size() == std::strlen(base) + 1 && name.compare(0, name.size() - 1, base) == 0)
			{
				const char c = name.back();
				const int channel = c == 'R' ? 0 : c == 'G' ? 1 : c == 'B' ? 2 : -1;
				if (channel >= 0) { (*setting)[channel] = value; channelSet = true; break; }
			}
		}
		if (channelSet) { continue; }
		// The hue curves' points: hueRed, satGreen, lumBlue and so on.
		bool curveSet = false;
		for (int i = 0; i < 8 && !curveSet; i++)
		{
			std::string color = hueCurveNames[i];
			color[0] = (char)std::toupper(color[0]);
			if (name == "hue" + color) { s.gradeHueShift[i] = value; curveSet = true; }
			else if (name == "sat" + color) { s.gradeHueSat[i] = value; curveSet = true; }
			else if (name == "lum" + color) { s.gradeHueLum[i] = value; curveSet = true; }
		}
		if (curveSet) { continue; }
		// The pop colors: "pop" (or "pop1"), "pop2", "pop3", then Amount,
		// Width, R, G or B: "popAmount", "pop2R".
		if (name.compare(0, 3, "pop") == 0)
		{
			std::string rest = name.substr(3);
			int pop = 0;
			if (!rest.empty() && rest[0] >= '1' && rest[0] <= '3') { pop = rest[0] - '1'; rest = rest.substr(1); }
			bool popSet = true;
			if (rest == "Amount") { s.gradePopAmount[pop] = value; }
			else if (rest == "Width") { s.gradePopWidth[pop] = value; }
			else if (rest == "R") { s.gradePopColor[pop].r = value; }
			else if (rest == "G") { s.gradePopColor[pop].g = value; }
			else if (rest == "B") { s.gradePopColor[pop].b = value; }
			else { popSet = false; }
			if (popSet) { continue; }
		}
		if (name == "on") { s.colorCorrection = value != 0.f ? 1 : 0; }
		else if (name == "temperature") { s.ccTemperature = value; }
		else if (name == "tint") { s.ccTint = value; }
		else if (name == "filterR") { s.ccFilter.r = value; }
		else if (name == "filterG") { s.ccFilter.g = value; }
		else if (name == "filterB") { s.ccFilter.b = value; }
		else if (name == "filterIntensity") { s.ccFilterIntensity = value; }
		else if (name == "saturation") { s.toneMapSaturation = value; }
		// sharpen sets near and far alike: the old uniform sharpening.
		else if (name == "sharpen") { s.sharpenNear = value; s.sharpenFar = value; }
		else if (name == "sharpenNear") { s.sharpenNear = value; }
		else if (name == "sharpenFar") { s.sharpenFar = value; }
		else if (name == "sharpenNearDistance") { s.sharpenNearDistance = value; }
		else if (name == "sharpenFarDistance") { s.sharpenFarDistance = value; }
		else if (name == "aberration") { s.chromaticAberration = value; }
		else if (name == "grain") { s.filmGrain = value; }
		else if (name == "grainShadows") { s.grainShadows = value; }
		else if (name == "grainMidtones") { s.grainMidtones = value; }
		else if (name == "grainHighlights") { s.grainHighlights = value; }
		else if (name == "grainSize") { s.grainSize = value; }
		else if (name == "vignette") { s.vignette = value; }
		else if (name == "tonemapper") { s.tonemapper = (int)value; }
		else if (name == "preset") { applyPreset(s, (int)value); }
		else if (name == "warmth") { s.gradeWarmth = value; }
		else if (name == "lookTint") { s.gradeTint = value; }
		else if (name == "shadowAmount") { s.gradeShadowAmount = value; }
		else if (name == "midtoneAmount") { s.gradeMidtoneAmount = value; }
		else if (name == "highlightAmount") { s.gradeHighlightAmount = value; }
		else if (name == "shadowR") { s.gradeShadowColor.r = value; }
		else if (name == "shadowG") { s.gradeShadowColor.g = value; }
		else if (name == "shadowB") { s.gradeShadowColor.b = value; }
		else if (name == "midtoneR") { s.gradeMidtoneColor.r = value; }
		else if (name == "midtoneG") { s.gradeMidtoneColor.g = value; }
		else if (name == "midtoneB") { s.gradeMidtoneColor.b = value; }
		else if (name == "highlightR") { s.gradeHighlightColor.r = value; }
		else if (name == "highlightG") { s.gradeHighlightColor.g = value; }
		else if (name == "highlightB") { s.gradeHighlightColor.b = value; }
		else if (name == "lookSaturation") { s.gradeSaturation = value; }
		else if (name == "colorBoost") { s.gradeColorBoost = value; }

		else if (name == "density") { s.gradeDensity = value; }
		else if (name == "throughHaze") { s.gradeThroughHaze = value != 0.f ? 1 : 0; }
		else if (name == "nightGrade") { s.nightGrade = value != 0.f ? 1 : 0; }
		else if (name == "nightSaturation") { s.nightSaturation = value; }
		else if (name == "nightVibrance") { s.nightVibrance = value; }
		else if (name == "nightGamma") { s.nightGamma = value; }
		else if (name == "nightWarmth") { s.nightWarmth = value; }
		else if (name == "nightExposure") { s.nightExposure = value; }
		else if (name == "printFilm") { s.gradePrintFilm = value; }
		else if (name == "halation") { s.gradeHalation = value; }
		else if (name == "halationSize") { s.gradeHalationSize = value; }
		else if (name == "halationThreshold") { s.gradeHalationThreshold = value; }

		else { std::printf("OURCRAFT_CC: no setting called %s\n", name.c_str()); }
	}
}

static float nightNow = 0;

void applyNightGrade(ShadingSettings &s, float night)
{
	nightNow = glm::clamp(night, 0.f, 1.f);
	if (!s.nightGrade || nightNow <= 0.f) { return; }
	const float n = nightNow;
	s.gradeSaturation *= glm::mix(1.f, s.nightSaturation, n);
	// Vibrance and gamma: how far from neutral (1) they go stays in part.
	s.toneMapVibrance = 1.f + (s.toneMapVibrance - 1.f) * glm::mix(1.f, s.nightVibrance, n);
	s.toneMapGamma = 1.f + (s.toneMapGamma - 1.f) * glm::mix(1.f, s.nightGamma, n);
	// The brightness and warmth go on the night's light (nightLightScale),
	// so a darker, cooler night leaves torches bright and warm.
}

glm::vec3 nightLightScale(const ShadingSettings &s, float night)
{
	const float n = glm::clamp(night, 0.f, 1.f);
	if (!s.colorCorrection || !s.nightGrade || n <= 0.f) { return glm::vec3(1.f); }
	// Warmth -1 a strong moonlight blue, 1 a lamp's orange, as a tint
	// whose luminance is 1.
	const float w = glm::clamp(s.nightWarmth, -1.f, 1.f);
	const glm::vec3 toward = w < 0.f ? glm::vec3(0.70f, 0.85f, 1.25f) : glm::vec3(1.25f, 1.0f, 0.70f);
	glm::vec3 tint = glm::pow(toward, glm::vec3(std::abs(w)));
	tint /= glm::dot(tint, glm::vec3(0.2126f, 0.7152f, 0.0722f));
	return glm::mix(glm::vec3(1.f), tint * s.nightExposure, n);
}

bool panelOpen() { return open; }

void closePanel()
{
	if (!open) { return; }
	open = false;
	saveShadingSettings();
}

void handleKeys()
{
	if (platform::isKeyReleased(platform::Button::F6))
	{
		if (open) { closePanel(); } else { open = true; }
	}
}

// A slider that right-click puts back to `byDefault`.
static void slider(const char *label, float *value, float low, float high, float byDefault,
	const char *format = "%.3f", const char *tip = nullptr, ImGuiSliderFlags flags = 0)
{
	ImGui::SliderFloat(label, value, low, high, format, flags);
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { *value = byDefault; }
	if (tip && ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tip); }
}

// A setting with a value for each of red, green and blue. Linked (the box
// before it ticked) it is one slider that sets all three alike; unticked,
// three sliders, one per channel. It shows unlinked whenever the channels
// differ (and stays so once unticked, until ticked again); ticking it sets
// all three to their average. Right-click resets what is under the mouse.
static std::unordered_map<const void *, bool> unlinked;

static void channelSlider(const char *label, glm::vec3 &value, float low, float high, float byDefault,
	const char *format, const char *tip)
{
	ImGui::PushID(label);
	bool &split = unlinked[&value];
	const bool alike = value.r == value.g && value.g == value.b;
	if (!alike) { split = true; }
	bool linked = !split;
	// The style's frames are see-through: an unticked box would not show.
	ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.3f, 0.3f, 0.3f, 1.f));
	const bool changed = ImGui::Checkbox("##linked", &linked);
	ImGui::PopStyleColor();
	if (changed)
	{
		split = !linked;
		if (linked) { value = glm::vec3((value.r + value.g + value.b) / 3.f); }
	}
	if (ImGui::IsItemHovered())
	{
		ImGui::SetTooltip("%s", linked ? "Linked: one value for red, green and blue.\nUntick to set each channel on its own."
			: "Per channel: red, green and blue each their own value.\nTick to link them (sets all three to their average).");
	}
	ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
	if (linked)
	{
		float v = value.r;
		ImGui::SliderFloat(label, &v, low, high, format);
		if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { v = byDefault; }
		value = glm::vec3(v);
		if (tip && ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tip); }
	}
	else
	{
		// The three share the slider's width, each tinted by its channel.
		const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
		const float each = std::max(1.f, (ImGui::CalcItemWidth() - 2.f * spacing) / 3.f);
		const char *names[3] = { "##r", "##g", "##b" };
		const char *prefixes[3] = { "R ", "G ", "B " };
		const ImVec4 tints[3] = { {0.45f, 0.12f, 0.12f, 1.f}, {0.12f, 0.38f, 0.14f, 1.f}, {0.14f, 0.2f, 0.5f, 1.f} };
		for (int c = 0; c < 3; c++)
		{
			if (c > 0) { ImGui::SameLine(0, spacing); }
			ImGui::PushStyleColor(ImGuiCol_FrameBg, tints[c]);
			ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(tints[c].x * 1.3f, tints[c].y * 1.3f, tints[c].z * 1.3f, 1.f));
			ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(tints[c].x * 1.5f, tints[c].y * 1.5f, tints[c].z * 1.5f, 1.f));
			ImGui::SetNextItemWidth(each);
			const std::string channelFormat = std::string(prefixes[c]) + format;
			ImGui::SliderFloat(names[c], &value[c], low, high, channelFormat.c_str());
			ImGui::PopStyleColor(3);
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { value[c] = byDefault; }
			if (tip && ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tip); }
		}
		ImGui::SameLine(0, spacing);
		const char *shown = std::strstr(label, "##");
		ImGui::TextUnformatted(label, shown ? shown : nullptr);
	}
	ImGui::PopID();
}

static void color(const char *label, glm::vec3 &value, glm::vec3 byDefault, const char *tip = nullptr)
{
	ImGui::ColorEdit3(label, &value[0], ImGuiColorEditFlags_Float);
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { value = byDefault; }
	if (tip && ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", tip); }
}

static void heading(const char *text)
{
	ImGui::Spacing();
	ImGui::TextUnformatted(text);
	ImGui::Separator();
}

static void resetBalance(ShadingSettings &s)
{
	const ShadingSettings d;
	s.ccExposure = d.ccExposure;
	s.ccBrightness = d.ccBrightness;
	s.ccContrast = d.ccContrast;
	s.ccMidpoint = d.ccMidpoint;
	s.ccTemperature = d.ccTemperature;
	s.ccTint = d.ccTint;
	s.ccFilter = d.ccFilter;
	s.ccFilterIntensity = d.ccFilterIntensity;
	s.toneMapSaturation = d.toneMapSaturation;
}

static void resetBase(ShadingSettings &s)
{
	const ShadingSettings d;
	s.toneMapVibrance = d.toneMapVibrance;
	s.toneMapGamma = d.toneMapGamma;
	s.toneMapShadowBoost = d.toneMapShadowBoost;
	s.toneMapHighlightBoost = d.toneMapHighlightBoost;
	s.toneMapLift = d.toneMapLift;
	s.toneMapGain = d.toneMapGain;
	s.exposure = d.exposure;
}

static void resetFinish(ShadingSettings &s)
{
	const ShadingSettings d;
	s.vignette = d.vignette;
	s.sharpenNear = d.sharpenNear;
	s.sharpenFar = d.sharpenFar;
	s.sharpenNearDistance = d.sharpenNearDistance;
	s.sharpenFarDistance = d.sharpenFarDistance;
	s.bloom = d.bloom;
	s.bloomMultiplier = d.bloomMultiplier;
	s.chromaticAberration = d.chromaticAberration;
	s.filmGrain = d.filmGrain;
	s.grainShadows = d.grainShadows;
	s.grainMidtones = d.grainMidtones;
	s.grainHighlights = d.grainHighlights;
	s.grainSize = d.grainSize;
}

static void resetNight(ShadingSettings &s)
{
	const ShadingSettings d;
	s.nightGrade = d.nightGrade;
	s.nightSaturation = d.nightSaturation;
	s.nightVibrance = d.nightVibrance;
	s.nightGamma = d.nightGamma;
	s.nightWarmth = d.nightWarmth;
	s.nightExposure = d.nightExposure;
}

static void hint(const char *text)
{
	ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
	ImGui::TextWrapped("%s", text);
	ImGui::PopStyleColor();
}

// One of the look's ranges: a swatch whose hue the range takes (a hue wheel
// when clicked) and how much of it.
static void hueRange(const char *label, glm::vec3 &color, float &amount, const char *tip)
{
	ImGui::PushID(label);
	ImGui::ColorEdit3("##hue", &color[0], ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_PickerHueWheel
		| ImGuiColorEditFlags_Float);
	if (ImGui::IsItemHovered()) { ImGui::SetTooltip("Click to pick the hue (only the hue matters,\nnot how saturated or bright the swatch is)."); }
	ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
	// (The item width is negative, from the right: the swatch's room is
	// already taken off.)
	slider(label, &amount, 0.f, 1.f, 0.f, "%.3f", tip);
	ImGui::PopID();
}

// A hue curve: its eight points over a strip of their hues, the curve
// through them around the wheel (red at both ends). Click near a point
// and drag up or down to move it; right-click resets the nearest point.
// `neutral` is the value that changes nothing (the middle line).
static void hueCurveEditor(const char *label, float points[8], float low, float high, float neutral,
	const char *format, const char *tip)
{
	ImGui::PushID(label);
	ImGui::TextUnformatted(label);
	ImGui::SameLine();
	if (ImGui::SmallButton("Flat")) { for (int k = 0; k < 8; k++) { points[k] = neutral; } }
	if (ImGui::IsItemHovered()) { ImGui::SetTooltip("Puts every point back to %s (no change).", label); }
	static std::unordered_map<ImGuiID, int> dragged;
	const float width = std::max(ImGui::GetContentRegionAvail().x, 100.f);
	const float height = ImGui::GetFontSize() * 6.f;
	const float strip = ImGui::GetFontSize() * 0.6f;
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImGuiID id = ImGui::GetID("##curve");
	ImGui::InvisibleButton("##curve", ImVec2(width, height + strip));
	ImDrawList *draw = ImGui::GetWindowDrawList();
	const float margin = 6.f; // so the end points' circles fit
	const float left = origin.x + margin, right = origin.x + width - margin;
	auto xOf = [&](float hue) { return left + (right - left) * hue / 360.f; };
	auto yOf = [&](float value) { return origin.y + 4.f + (height - 8.f) * (high - value) / (high - low); };
	auto valueOf = [&](float y) { return glm::clamp(high - (y - origin.y - 4.f) / (height - 8.f) * (high - low), low, high); };
	auto hueColor = [](float hue, float alpha) {
		float r, g, b;
		ImGui::ColorConvertHSVtoRGB(hue / 360.f, 0.75f, 0.9f, r, g, b);
		return ImGui::GetColorU32(ImVec4(r, g, b, alpha));
	};
	draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ImGui::GetColorU32(ImVec4(0.1f, 0.1f, 0.1f, 1.f)));
	for (int k = 0; k < 8; k++)
	{
		draw->AddLine(ImVec2(xOf(hueCurveHues[k]), origin.y), ImVec2(xOf(hueCurveHues[k]), origin.y + height),
			ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.06f)));
	}
	draw->AddLine(ImVec2(left, yOf(neutral)), ImVec2(right, yOf(neutral)), ImGui::GetColorU32(ImVec4(1.f, 1.f, 1.f, 0.25f)));
	// The strip of hues under it.
	const int slices = 72;
	for (int k = 0; k < slices; k++)
	{
		const float h0 = 360.f * k / slices, h1 = 360.f * (k + 1) / slices;
		draw->AddRectFilledMultiColor(ImVec2(xOf(h0), origin.y + height), ImVec2(xOf(h1), origin.y + height + strip),
			hueColor(h0, 1.f), hueColor(h1, 1.f), hueColor(h1, 1.f), hueColor(h0, 1.f));
	}
	// The curve.
	ImVec2 line[121];
	for (int k = 0; k <= 120; k++)
	{
		const float hue = 3.f * k;
		line[k] = ImVec2(xOf(hue), yOf(glm::clamp(hueCurveAt(points, hue), low, high)));
	}
	draw->AddPolyline(line, 121, ImGui::GetColorU32(ImVec4(0.9f, 0.9f, 0.9f, 1.f)), 0, 2.f);
	// The point nearest the mouse across (the red one also at 360).
	const ImVec2 mouse = ImGui::GetIO().MousePos;
	int nearest = 0;
	float best = 1e9f;
	for (int k = 0; k <= 8; k++)
	{
		const float d = std::abs(mouse.x - xOf(hueCurveHues[k]));
		if (d < best) { best = d; nearest = k % 8; }
	}
	if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { dragged[id] = nearest; }
	if (ImGui::IsItemActive() && dragged.count(id)) { points[dragged[id]] = valueOf(mouse.y); }
	if (!ImGui::IsItemActive()) { dragged.erase(id); }
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { points[nearest] = neutral; }
	const bool hovered = ImGui::IsItemHovered();
	const int marked = dragged.count(id) ? dragged[id] : (hovered ? nearest : -1);
	for (int k = 0; k <= 8; k++)
	{
		const ImVec2 at(xOf(hueCurveHues[k]), yOf(points[k % 8]));
		draw->AddCircleFilled(at, k % 8 == marked ? 6.f : 4.5f, hueColor(hueCurveHues[k], 1.f));
		draw->AddCircle(at, k % 8 == marked ? 6.f : 4.5f, ImGui::GetColorU32(ImVec4(0.f, 0.f, 0.f, 1.f)));
	}
	if (marked >= 0)
	{
		char value[32];
		std::snprintf(value, sizeof(value), format, points[marked]);
		ImGui::SetTooltip("%s: %s\n%s", hueCurveNames[marked], value, tip);
	}
	ImGui::PopID();
}

// For scripted shots of the panel (OURCRAFT_F6_SCROLL=pixels): the panel
// scrolled down that far and its folded parts open, as no mouse can do it.
static float scriptedScroll()
{
	static const char *env = std::getenv("OURCRAFT_F6_SCROLL");
	return env ? (float)std::atof(env) : -1.f;
}

static void openWhenScripted()
{
	if (scriptedScroll() >= 0.f) { ImGui::SetNextItemOpen(true, ImGuiCond_Always); }
}

// The look's preset picker: the one chosen, "(changed)" once a control has
// moved from it, and Revert to go back to it.
static void presetPicker(ShadingSettings &s)
{
	const int matching = matchingPreset(s);
	std::string shown = presetName(matching >= 0 ? matching : s.gradePreset);
	if (matching < 0) { shown += " (changed)"; }
	if (ImGui::BeginCombo("Preset", shown.c_str()))
	{
		for (int i = 0; i < presetCount(); i++)
		{
			if (ImGui::Selectable(presetName(i), i == matching)) { applyPreset(s, i); }
			if (ImGui::IsItemHovered()) { ImGui::SetTooltip("%s", looks[i].about); }
		}
		ImGui::EndCombo();
	}
	if (ImGui::IsItemHovered() && matching >= 0) { ImGui::SetTooltip("%s", looks[matching].about); }
	if (matching < 0)
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Revert")) { applyPreset(s, s.gradePreset); }
		if (ImGui::IsItemHovered()) { ImGui::SetTooltip("Back to %s as it comes.", presetName(s.gradePreset)); }
	}
}

void panel()
{
	if (!open) { return; }
	ShadingSettings &s = getShadingSettings();

	ImGui::SetNextWindowSize({560, 940}, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos({40, 40}, ImGuiCond_FirstUseEver);
	// The style's window background is see-through; this one is read over
	// the world, so nearly opaque.
	ImGui::PushStyleColor(ImGuiCol_WindowBg, {20 / 255.f, 20 / 255.f, 20 / 255.f, 0.92f});
	bool keepOpen = true;
	const bool shown = ImGui::Begin("Color grading (F6)", &keepOpen, ImGuiWindowFlags_NoDocking);
	ImGui::PopStyleColor();
	if (shown)
	{
		bool on = s.colorCorrection != 0;
		if (ImGui::Checkbox("On (untick to compare)", &on)) { s.colorCorrection = on ? 1 : 0; }
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("Turns off the balance, the look, sharpening, aberration\n"
				"and grain; the tone mapper and its base adjustments stay.");
		}
		ImGui::SameLine();
		if (ImGui::Button("Reset all"))
		{
			resetBalance(s);
			resetBase(s);
			applyPreset(s, 0);
			resetFinish(s);
			resetNight(s);
		}
		hint("Work top to bottom: first balance the picture so white looks white "
			"and it is bright enough, then give it a look. Right-click a control "
			"to reset it; Ctrl+click to type a value. docs/colorGrading.md explains it all.");
		// The labels keep about 11 characters' room, however wide the window.
		ImGui::PushItemWidth(-ImGui::GetFontSize() * 11.f);

		heading("1. Balance (before the tone mapper)");
		hint("The box before a slider links red, green and blue; untick it to set "
			"each channel on its own.");
		channelSlider("Exposure", s.ccExposure, 0.f, 4.f, 1.f, "%.3f",
			"Multiplies the light (2 is twice as bright, one stop).");
		slider("Temperature", &s.ccTemperature, -1.f, 1.f, 0.f, "%.3f",
			"White balance: left cooler (bluer), right warmer (more orange).");
		slider("Tint", &s.ccTint, -1.f, 1.f, 0.f, "%.3f",
			"White balance: left greener, right more magenta.");
		channelSlider("Contrast", s.ccContrast, 0.f, 3.f, 1.f, "%.3f",
			"Scene contrast: light above the midpoint is pushed up, below it down.");
		channelSlider("Midpoint", s.ccMidpoint, 0.01f, 1.f, 0.18f, "%.3f",
			"The light contrast pivots on (0.18 is mid grey); it stays put.");
		channelSlider("Brightness", s.ccBrightness, -0.25f, 0.25f, 0.f, "%.4f",
			"Added to the light: small values go far in the shadows.");
		color("Color filter", s.ccFilter, glm::vec3(1.f),
			"Multiplies the light by this color, like a gel on the lens (white: none).");
		slider("Filter intensity", &s.ccFilterIntensity, 0.f, 3.f, 1.f, "%.3f",
			"How strongly the filter applies; past 1 also brightens.");
		slider("Saturation", &s.toneMapSaturation, 0.f, 2.f, 1.f, "%.3f",
			"0 grey, 1 as is, 2 twice as colorful (also in Settings).");
		if (ImGui::Button("Reset balance")) { resetBalance(s); }

		heading("2. Tone mapper");
		ImGui::Combo("Tone mapper", &s.tonemapper, "ACES\0AgX\0ZCAM\0Uncharted\0PBR neutral\0");
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("How light brighter than the screen can show is squeezed in.\n"
				"ACES: contrasty, saturated. AgX: soft, natural, bright colors fade to white.\n"
				"PBR neutral: keeps colors as they are. Uncharted: gentle filmic. ZCAM: perceptual.");
		}
		if (ImGui::TreeNode("Base adjustments (also in Settings)"))
		{
			hint("Older controls on the HDR picture before the tone mapper. They "
				"act as described here, not always as their names suggest.");
			slider("Vibrance", &s.toneMapVibrance, 0.f, 2.f, 1.f, "%.3f",
				"Saturation that affects dull colors and leaves bright ones.");
			slider("Gamma", &s.toneMapGamma, 0.1f, 2.f, 1.f, "%.3f",
				"A power on the HDR light: above 1 darkens the darks and\n"
				"brightens light above 1 (more contrast); below 1 flattens.");
			slider("Shadow boost", &s.toneMapShadowBoost, -1.f, 1.f, 0.f, "%.3f",
				"Brightens (or darkens) everything except the darkest parts:\n"
				"fades in from black and is full from linear 0.5 up.");
			slider("Highlight boost", &s.toneMapHighlightBoost, -1.f, 1.f, 0.f, "%.3f",
				"Brightens (or darkens) the light above linear 0.5, fully above 1.");
			color("Lift", s.toneMapLift, glm::vec3(0.5f), "Adds to the HDR light, per channel (grey 0.5 is none).");
			color("Gain", s.toneMapGain, glm::vec3(0.5f), "Multiplies the HDR light, per channel (grey 0.5 is none).");
			if (ImGui::Button("Reset base")) { resetBase(s); }
			ImGui::TreePop();
		}

		heading("3. Look (after the tone mapper)");
		presetPicker(s);
		hint("A preset sets everything in this section; change anything after.");
		slider("Warmth", &s.gradeWarmth, -1.f, 1.f, 0.f, "%.3f",
			"Added to the white balance: left cooler, right warmer.");
		slider("Green-magenta", &s.gradeTint, -1.f, 1.f, 0.f, "%.3f",
			"Added to the white balance's tint: left greener, right more magenta.");
		channelSlider("Contrast##look", s.gradeContrast, -1.f, 1.f, 0.f, "%.3f",
			"An S-curve: right darker shadows and brighter highlights, left flatter.\n"
			"Black, mid grey and white stay where they are. Adds to Toe and Shoulder.");
		channelSlider("Toe", s.gradeToe, -1.f, 1.f, 0.f, "%.3f",
			"The curve's dark half: right deeper, crushed shadows; left lifted, open shadows.");
		channelSlider("Shoulder", s.gradeShoulder, -1.f, 1.f, 0.f, "%.3f",
			"The curve's bright half: right brighter, punchier highlights; left softer, rolled off.");
		channelSlider("Shadows (lift)", s.gradeShadows, -0.2f, 0.2f, 0.f, "%.3f",
			"Moves black: right lifts it to grey (a faded, matte look), left crushes\n"
			"the darkest parts to black. White stays.");
		channelSlider("Midtones (gamma)", s.gradeMidtones, -1.f, 1.f, 0.f, "%.3f",
			"Brightens (right) or darkens (left) the mid tones; black and white stay.");
		channelSlider("Highlights (gain)", s.gradeHighlights, -0.5f, 0.5f, 0.f, "%.3f",
			"Scales everything from white down: right brighter (whites clip), left dimmer\n"
			"whites. Black stays.");
		hueRange("Shadow color", s.gradeShadowColor, s.gradeShadowAmount,
			"How much the shadows take the swatch's hue (brightness stays).");
		hueRange("Midtone color", s.gradeMidtoneColor, s.gradeMidtoneAmount,
			"How much the mid tones take the swatch's hue (brightness stays).");
		hueRange("Highlight color", s.gradeHighlightColor, s.gradeHighlightAmount,
			"How much the highlights take the swatch's hue (brightness stays).");
		slider("Look saturation", &s.gradeSaturation, 0.f, 2.f, 1.f, "%.3f",
			"0 black and white, 1 as is, 2 twice as colorful.");
		slider("Color boost", &s.gradeColorBoost, -1.f, 1.f, 0.f, "%.3f",
			"Saturation for the dull colors only: left mutes them toward grey,\n"
			"right makes them richer. Vivid colors keep theirs (at -1 a pure\n"
			"color keeps all of it, a half-saturated one half).");
		for (int i = 0; i < 3; i++)
		{
			const ShadingSettings d;
			const std::string color = "Pop color " + std::to_string(i + 1);
			const std::string width = "Pop " + std::to_string(i + 1) + " width";
			hueRange(color.c_str(), s.gradePopColor[i], s.gradePopAmount[i],
				"Makes the swatch's hue more saturated (1: three times), the rest\n"
				"alone. With Color boost or saturation down, these colors pop.\n"
				"Three pop colors, each its own hue and width; where two bands\n"
				"overlap, both add.");
			slider(width.c_str(), &s.gradePopWidth[i], 10.f, 180.f, d.gradePopWidth[i], "%.0f degrees",
				"How wide a band of hues around this pop color takes it: full\n"
				"at its hue, fading to none half this many degrees either side.");
		}
		slider("Density", &s.gradeDensity, 0.f, 1.f, 0.f, "%.3f",
			"Darkens colors by how saturated they are, as on film stock: greys\n"
			"and white stay, a pure color loses up to half its brightness at 1.\n"
			"Rich, deep color without more saturation.");
		slider("Print film", &s.gradePrintFilm, 0.f, 1.f, 0.f, "%.3f",
			"Print stock's curve, last of the tones: each color channel its own\n"
			"S-curve (red's steepest, blue's flattest), so more contrast, cyan-blue\n"
			"shadows and warm highlights. Mid grey, black and white stay.");
		slider("Halation", &s.gradeHalation, 0.f, 1.f, 0.f, "%.3f",
			"Film's red-orange glow just outside bright edges (sky behind leaves,\n"
			"the sun, lamps): found from the light before the tone mapper that is\n"
			"brighter than Halation from, and added before the rest of the look.");
		slider("Halation size", &s.gradeHalationSize, 2.f, 40.f, 10.f, "%.1f pixels",
			"How far the halation reaches past a bright edge, in pixels at 1080 lines.");
		slider("Halation from", &s.gradeHalationThreshold, 0.1f, 4.f, 0.3f, "%.2f",
			"How bright light must be to halate, before the tone mapper (1 is white).\n"
			"Lower: the daytime sky behind leaves glows too; higher: only the sun,\n"
			"lamps and glints.", ImGuiSliderFlags_Logarithmic);
		openWhenScripted();
		if (ImGui::TreeNode("Hue curves"))
		{
			hint("Each curve has a point at eight hues; drag a point up or down "
				"(click near it). Right-click resets the nearest point.");
			hueCurveEditor("Hue vs hue", s.gradeHueShift, -60.f, 60.f, 0.f, "%+.0f degrees",
				"Turns these colors' hue: up toward the next hue to the right\n"
				"(red to orange to yellow), down the other way. Greys stay.");
			hueCurveEditor("Hue vs saturation", s.gradeHueSat, 0.f, 2.f, 1.f, "x%.2f",
				"Multiplies these colors' saturation: 0 grey, 1 as is, 2 twice.");
			hueCurveEditor("Hue vs brightness", s.gradeHueLum, -1.f, 1.f, 0.f, "%+.2f",
				"Darkens (down) or brightens (up) these colors: -1 half as bright,\n"
				"1 twice, at full color; the duller the color the less, greys stay.");
			if (ImGui::SmallButton("Flatten all three")) { flattenCurves(s); }
			ImGui::TreePop();
		}
		{
			bool throughHaze = s.gradeThroughHaze != 0;
			if (ImGui::Checkbox("See through haze", &throughHaze)) { s.gradeThroughHaze = throughHaze ? 1 : 0; }
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("The pop colors and hue curves judge each pixel's hue as it is\n"
					"without the distance haze, and change it under the haze. Far\n"
					"away the haze turns reds toward the sky's color and dulls them,\n"
					"so without this a far red tree is outside its pop color's band.\n"
					"Off: they judge the hazed color, so far colors pop less or not at all.");
			}
		}
		if (ImGui::Button("Reset look")) { applyPreset(s, 0); }

		heading("Night");
		{
			const ShadingSettings d;
			bool nightOn = s.nightGrade != 0;
			if (ImGui::Checkbox("Night grade", &nightOn)) { s.nightGrade = nightOn ? 1 : 0; }
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("Changes to the grade above that fade in with the night sky, after\n"
					"sunset, so a grade made at noon holds up in the dark. Each one\n"
					"changes the day's value, so the day grade carries into the night.");
			}
			ImGui::SameLine();
			ImGui::TextDisabled("night now %d%%", (int)std::round(nightNow * 100.f));
			slider("Saturation##night", &s.nightSaturation, 0.f, 2.f, d.nightSaturation, "x%.2f",
				"Multiplies Look saturation at night: below 1 the dark is less colorful,\n"
				"as the eye sees it. Right-click for the default; 1 changes nothing.");
			slider("Vibrance kept", &s.nightVibrance, 0.f, 1.f, d.nightVibrance, "%.2f",
				"How much of Vibrance's boost (base adjustments) stays at night. In the\n"
				"dark nearly everything is a dull color, which vibrance pushes hardest.\n"
				"1 all of it, 0 none.");
			slider("Gamma kept", &s.nightGamma, 0.f, 1.f, d.nightGamma, "%.2f",
				"How much of Gamma's darkening of the darks (base adjustments, above 1)\n"
				"stays at night. At night nearly everything is dark, so a gamma that adds\n"
				"punch at noon crushes it to black. 1 all of it, 0 none.");
			slider("Moonlight warmth", &s.nightWarmth, -1.f, 1.f, d.nightWarmth, "%+.3f",
				"The color of the night's light (the moon and the sky light): left\n"
				"cooler, bluer moonlight, right warmer. Torches and other lights keep\n"
				"their own warm color, so a cool night sets them off.");
			slider("Night brightness", &s.nightExposure, 0.25f, 4.f, d.nightExposure, "x%.2f",
				"How bright the night's light is: the moon, the sky light and the night\n"
				"sky. Below 1 darker nights, above brighter. Torches and other lights\n"
				"stay as bright as they are, so a dark night makes them matter.",
				ImGuiSliderFlags_Logarithmic);
			if (ImGui::Button("Reset night")) { resetNight(s); }
		}

		heading("4. Lens and finish");
		slider("Vignette", &s.vignette, 0.f, 1.f, 0.15f, "%.3f",
			"Darkens the corners, drawing the eye to the middle (also in Settings).");
		{
			const ShadingSettings d;
			slider("Sharpen near", &s.sharpenNear, 0.f, 2.f, d.sharpenNear, "%.3f",
				"Contrast-adaptive sharpening (AMD's CAS) of what is near the camera:\n"
				"brings back detail the TAA and FXAA soften, without halos on strong\n"
				"edges. 0.3-0.5 is subtle, 1 is CAS's strongest; past 1 it is pushed further.\n"
				"The hand and held item get at most 0.5.");
			slider("Sharpen far", &s.sharpenFar, 0.f, 2.f, d.sharpenFar, "%.3f",
				"The sharpening of what is far away, and of the sky. Far grass and\n"
				"leaves shimmer under the TAA; sharpening them makes that stronger.");
			ImGui::SliderFloat("Near up to", &s.sharpenNearDistance, 0.f, 256.f, "%.1f blocks",
				ImGuiSliderFlags_Logarithmic);
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { s.sharpenNearDistance = d.sharpenNearDistance; }
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("Up to this distance from the camera everything takes the near\n"
					"sharpening; beyond it, it fades smoothly toward the far one.");
			}
			if (s.sharpenFarDistance < s.sharpenNearDistance) { s.sharpenFarDistance = s.sharpenNearDistance; }
			ImGui::SliderFloat("Far from", &s.sharpenFarDistance, 0.f, 256.f, "%.1f blocks",
				ImGuiSliderFlags_Logarithmic);
			if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) { s.sharpenFarDistance = d.sharpenFarDistance; }
			if (ImGui::IsItemHovered())
			{
				ImGui::SetTooltip("From this distance on (and the sky) only the far sharpening is\n"
					"left. The wider the gap from Near up to, the softer the change.");
			}
			if (s.sharpenNearDistance > s.sharpenFarDistance) { s.sharpenNearDistance = s.sharpenFarDistance; }
		}
		slider("Aberration", &s.chromaticAberration, 0.f, 1.f, 0.f, "%.3f",
			"Chromatic aberration: red and blue split apart toward the corners,\n"
			"like a cheap lens; none in the middle. 1 is 12 pixels at the corners.");
		slider("Film grain", &s.filmGrain, 0.f, 1.f, 0.f, "%.3f",
			"Moving grey specks, as much as Grain by tone gives each range,\n"
			"none on pure black or white.");
		openWhenScripted();
		if (ImGui::TreeNode("Grain by tone"))
		{
			const ShadingSettings d;
			slider("Shadows##grain", &s.grainShadows, 0.f, 2.f, d.grainShadows, "%.3f",
				"How much grain the shadows take (strongest at a quarter brightness).");
			slider("Midtones##grain", &s.grainMidtones, 0.f, 2.f, d.grainMidtones, "%.3f",
				"How much grain the mid tones take (strongest at half brightness).\n"
				"Down keeps the middle of the picture clean.");
			slider("Highlights##grain", &s.grainHighlights, 0.f, 2.f, d.grainHighlights, "%.3f",
				"How much grain the highlights take (strongest at three quarters).");
			slider("Grain size", &s.grainSize, 1.f, 4.f, d.grainSize, "%.2f pixels",
				"How big the specks are, in screen pixels.");
			ImGui::TreePop();
		}
		bool bloomOn = s.bloom != 0;
		if (ImGui::Checkbox("Bloom", &bloomOn)) { s.bloom = bloomOn ? 1 : 0; }
		if (ImGui::IsItemHovered()) { ImGui::SetTooltip("The glow around bright things, and the haze over a bright sky."); }
		slider("Bloom strength", &s.bloomMultiplier, 0.f, 1.f, 0.5f, "%.3f",
			"How strong the glow is (also in Settings).");
		ImGui::Checkbox("FXAA", &s.FXAA);
		if (ImGui::Button("Reset lens and finish")) { resetFinish(s); }

		ImGui::PopItemWidth();
		ImGui::Spacing();
		hint("With the PSX look on, sharpen, grain, halation and FXAA are skipped.");
		if (scriptedScroll() >= 0.f) { ImGui::SetScrollY(scriptedScroll()); }
	}
	ImGui::End();
	if (!keepOpen) { closePanel(); }
}

}
