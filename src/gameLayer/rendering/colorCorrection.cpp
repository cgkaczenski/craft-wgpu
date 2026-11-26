#include "rendering/colorCorrection.h"
#include "rendering/renderSettings.h"
#include "rendering/wgpuWorld.h"
#include "platformInput.h"

#include <glm/glm.hpp>
#include <imgui.h>
#include <algorithm>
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

	bool sameLook(const ShadingSettings &s, const Look &b)
	{
		return near(s.gradeWarmth, b.warmth) && near(s.gradeTint, b.tint) && near(s.gradeContrast, b.contrast)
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
	const bool on = toe != glm::vec3(0.f) || shoulder != glm::vec3(0.f) || lift != glm::vec3(0.f)
		|| gammaExponent != glm::vec3(1.f) || gain != glm::vec3(1.f)
		|| saturation != 1.f || lighting.gradeShadowTint != glm::vec3(0.f)
		|| lighting.gradeMidtoneTint != glm::vec3(0.f) || lighting.gradeHighlightTint != glm::vec3(0.f);
	lighting.gradeCurve = glm::vec4(0.f, 0.f, saturation, on ? 1.f : 0.f);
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
		else { std::printf("OURCRAFT_CC: no setting called %s\n", name.c_str()); }
	}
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
	const char *format = "%.3f", const char *tip = nullptr)
{
	ImGui::SliderFloat(label, value, low, high, format);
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
	if (ImGui::IsItemHovered()) { ImGui::SetTooltip("Click to pick the hue (only the hue and how\nsaturated it is matter, not how bright)."); }
	ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
	// (The item width is negative, from the right: the swatch's room is
	// already taken off.)
	slider(label, &amount, 0.f, 1.f, 0.f, "%.3f", tip);
	ImGui::PopID();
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
		if (ImGui::Button("Reset look")) { applyPreset(s, 0); }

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
			"Moving grey specks, most in the mid tones, none in black or white.");
		bool bloomOn = s.bloom != 0;
		if (ImGui::Checkbox("Bloom", &bloomOn)) { s.bloom = bloomOn ? 1 : 0; }
		if (ImGui::IsItemHovered()) { ImGui::SetTooltip("The glow around bright things, and the haze over a bright sky."); }
		slider("Bloom strength", &s.bloomMultiplier, 0.f, 1.f, 0.5f, "%.3f",
			"How strong the glow is (also in Settings).");
		ImGui::Checkbox("FXAA", &s.FXAA);
		if (ImGui::Button("Reset lens and finish")) { resetFinish(s); }

		ImGui::PopItemWidth();
		ImGui::Spacing();
		hint("With the PSX look on, sharpen, grain and FXAA are skipped.");
	}
	ImGui::End();
	if (!keepOpen) { closePanel(); }
}

}
