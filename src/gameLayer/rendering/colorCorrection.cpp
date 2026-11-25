#include "rendering/colorCorrection.h"
#include "rendering/renderSettings.h"
#include "platformInput.h"

#include <glm/glm.hpp>
#include <imgui.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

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
		if (name == "on") { s.colorCorrection = value != 0.f ? 1 : 0; }
		else if (name == "exposure") { s.ccExposure = value; }
		else if (name == "brightness") { s.ccBrightness = value; }
		else if (name == "contrast") { s.ccContrast = value; }
		else if (name == "midpoint") { s.ccMidpoint = value; }
		else if (name == "temperature") { s.ccTemperature = value; }
		else if (name == "tint") { s.ccTint = value; }
		else if (name == "filterR") { s.ccFilter.r = value; }
		else if (name == "filterG") { s.ccFilter.g = value; }
		else if (name == "filterB") { s.ccFilter.b = value; }
		else if (name == "filterIntensity") { s.ccFilterIntensity = value; }
		else if (name == "saturation") { s.toneMapSaturation = value; }
		else if (name == "sharpen") { s.sharpen = value; }
		else if (name == "aberration") { s.chromaticAberration = value; }
		else if (name == "grain") { s.filmGrain = value; }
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

static void resetCorrection(ShadingSettings &s)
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

static void resetGrade(ShadingSettings &s)
{
	const ShadingSettings d;
	s.toneMapVibrance = d.toneMapVibrance;
	s.toneMapGamma = d.toneMapGamma;
	s.toneMapShadowBoost = d.toneMapShadowBoost;
	s.toneMapHighlightBoost = d.toneMapHighlightBoost;
	s.toneMapLift = d.toneMapLift;
	s.toneMapGain = d.toneMapGain;
	s.vignette = d.vignette;
	s.exposure = d.exposure;
}

static void resetFinish(ShadingSettings &s)
{
	const ShadingSettings d;
	s.sharpen = d.sharpen;
	s.bloom = d.bloom;
	s.bloomMultiplier = d.bloomMultiplier;
	s.chromaticAberration = d.chromaticAberration;
	s.filmGrain = d.filmGrain;
}

void panel()
{
	if (!open) { return; }
	ShadingSettings &s = getShadingSettings();

	ImGui::SetNextWindowSize({520, 700}, ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos({40, 40}, ImGuiCond_FirstUseEver);
	// The style's window background is see-through; this one is read over
	// the world, so nearly opaque.
	ImGui::PushStyleColor(ImGuiCol_WindowBg, {20 / 255.f, 20 / 255.f, 20 / 255.f, 0.92f});
	bool keepOpen = true;
	const bool shown = ImGui::Begin("Color correction (F6)", &keepOpen, ImGuiWindowFlags_NoDocking);
	ImGui::PopStyleColor();
	if (shown)
	{
		bool on = s.colorCorrection != 0;
		if (ImGui::Checkbox("On (untick to compare)", &on)) { s.colorCorrection = on ? 1 : 0; }
		if (ImGui::IsItemHovered())
		{
			ImGui::SetTooltip("Turns off this panel's color correction, sharpening,\n"
				"chromatic aberration and grain; the grading stays.");
		}
		ImGui::SameLine();
		if (ImGui::Button("Reset all"))
		{
			resetCorrection(s);
			resetGrade(s);
			resetFinish(s);
		}
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("Right-click a control to reset it. Ctrl+click to type a value.");
		ImGui::PopStyleColor();
		// The labels keep about 11 characters' room, however wide the window.
		ImGui::PushItemWidth(-ImGui::GetFontSize() * 11.f);

		heading("Color correct (before the tone mapper)");
		slider("Exposure", &s.ccExposure, 0.f, 4.f, 1.f, "%.3f",
			"Multiplies the picture (higher is brighter).");
		slider("Brightness", &s.ccBrightness, -0.25f, 0.25f, 0.f, "%.4f",
			"Added to the picture (linear, so small values go far in the shadows).");
		slider("Contrast", &s.ccContrast, 0.f, 3.f, 1.f, "%.3f",
			"The slope about the midpoint: values above it move up, below it down.");
		slider("Midpoint", &s.ccMidpoint, 0.01f, 1.f, 0.18f, "%.3f",
			"Contrast's midpoint: the linear value it pivots on (0.18 is mid grey).");
		slider("Temperature", &s.ccTemperature, -1.f, 1.f, 0.f, "%.3f",
			"White balance: left cooler (bluer), right warmer (more orange).");
		slider("Tint", &s.ccTint, -1.f, 1.f, 0.f, "%.3f",
			"White balance: left greener, right more magenta.");
		color("Color filter", s.ccFilter, glm::vec3(1.f),
			"Multiplies the picture by this color (white: no change).");
		slider("Filter intensity", &s.ccFilterIntensity, 0.f, 3.f, 1.f, "%.3f",
			"How strongly the filter applies; past 1 also brightens.");
		slider("Saturation", &s.toneMapSaturation, 0.f, 2.f, 1.f, "%.3f",
			"0 grey, 1 as is, 2 twice as colorful (also in Settings).");
		if (ImGui::Button("Reset color correct")) { resetCorrection(s); }

		heading("Tone mapping and grading");
		ImGui::Combo("Tone mapper", &s.tonemapper, "ACES\0AgX\0ZCAM\0Uncharted\0PBR neutral\0");
		slider("Vibrance", &s.toneMapVibrance, 0.f, 2.f, 1.f);
		slider("Gamma", &s.toneMapGamma, 0.1f, 2.f, 1.f);
		slider("Shadow boost", &s.toneMapShadowBoost, -1.f, 1.f, 0.f);
		slider("Highlight boost", &s.toneMapHighlightBoost, -1.f, 1.f, 0.f);
		color("Lift (shadows)", s.toneMapLift, glm::vec3(0.5f), "Grey (0.5) is no change.");
		color("Gain (highlights)", s.toneMapGain, glm::vec3(0.5f), "Grey (0.5) is no change.");
		slider("Vignette", &s.vignette, 0.f, 1.f, 0.15f);
		if (ImGui::Button("Reset grading")) { resetGrade(s); }

		heading("Lens and finish");
		slider("Sharpen", &s.sharpen, 0.f, 1.f, 0.f, "%.3f",
			"Contrast-adaptive sharpening (AMD's CAS): brings back detail the\n"
			"TAA and FXAA soften, without halos on strong edges.");
		slider("Aberration", &s.chromaticAberration, 0.f, 1.f, 0.f, "%.3f",
			"Chromatic aberration: red and blue split apart toward the corners,\nlike a cheap lens.");
		slider("Film grain", &s.filmGrain, 0.f, 1.f, 0.f, "%.3f",
			"Moving grey noise, most in the mid tones.");
		bool bloomOn = s.bloom != 0;
		if (ImGui::Checkbox("Bloom", &bloomOn)) { s.bloom = bloomOn ? 1 : 0; }
		if (ImGui::IsItemHovered()) { ImGui::SetTooltip("The glow around bright things, and the haze over a bright sky."); }
		slider("Bloom strength", &s.bloomMultiplier, 0.f, 1.f, 0.5f, "%.3f",
			"How strong the glow is (also in Settings).");
		ImGui::Checkbox("FXAA", &s.FXAA);
		if (ImGui::Button("Reset lens and finish")) { resetFinish(s); }

		ImGui::PopItemWidth();
		ImGui::Spacing();
		ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
		ImGui::TextWrapped("With the PSX look on, sharpen, grain and FXAA are skipped.");
		ImGui::PopStyleColor();
	}
	ImGui::End();
	if (!keepOpen) { closePanel(); }
}

}
