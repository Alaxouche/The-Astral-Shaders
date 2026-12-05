#include "Features/TreeWind.h"
#include "Features/Wind.h"

#include "Globals.h"
#include "I18n/I18n.h"
#include "Menu.h"
#include "State.h"
#include "Utils/DebugSection.h"
#include "Utils/UI.h"

#include <algorithm>
#include <array>
#include <cmath>

#define I18N_KEY_PREFIX "feature.wind."

using namespace WindSettingsLimits;

namespace
{
	constexpr uint32_t kGrassWindSpringTextureCount = 4;
	constexpr uint32_t kGrassWindSpringBytesPerPixel = 8;
	constexpr double kBytesPerMiB = 1024.0 * 1024.0;

	void Tooltip(const char* a_text)
	{
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextUnformatted(a_text);
	}

	/** @brief Picks one of the allowed spring texture sizes; returns true when it changed. */
	bool TextureSizeCombo(const char* a_label, uint32_t& a_textureSize)
	{
		static constexpr const char* labels[] = { "32", "64", "128", "256", "512", "1024" };
		static_assert(std::size(labels) == kGrassWindSpringTextureSizes.size());
		const auto found = std::ranges::find(kGrassWindSpringTextureSizes, a_textureSize);
		int index = found != kGrassWindSpringTextureSizes.end() ? static_cast<int>(std::distance(kGrassWindSpringTextureSizes.begin(), found)) : 0;
		if (!ImGui::Combo(a_label, &index, labels, static_cast<int>(std::size(labels))))
			return false;
		a_textureSize = kGrassWindSpringTextureSizes[static_cast<std::size_t>(index)];
		return true;
	}
}

void Wind::DrawSettings()
{
	if (!Util::BeginPillTabBar("##WindTabs"))
		return;
	if (Util::BeginPillTabItem(T(TKEY("tab_wind_field"), "Wind Field"))) {
		DrawWindFieldSettings();
		Util::EndPillTabItem();
	}
	DrawWindEffectsSettings();
	DrawTreeSettings();
	// Tree Wind sways the distant tree LOD; it has no feature list entry and lives in this tab.
	if (auto& treeWind = globals::features::treeWind; treeWind.loaded && Util::BeginPillTabItem(std::format("{}###DistantTrees", T(TKEY("tab_distant_trees"), "Distant Trees")).c_str())) {
		treeWind.DrawSettings();
		Util::EndPillTabItem();
	}
	DrawGrassWindSettings();
	Util::EndPillTabBar();
}

void Wind::DrawWindFieldSettings()
{
	ImGui::TextWrapped("%s", T(TKEY("wind_field_intro"), "Gusts are a travelling noise field oriented along the weather's wind. Speed comes from the weather; these controls shape the gusts."));

	ImGui::SliderFloat(T(TKEY("wind_field_transition_duration"), "Direction Blend Period"),
		&settings.windFieldDirectionTransitionDuration, kWindFieldDirectionTransitionDurationMin,
		kWindFieldDirectionTransitionDurationMax, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("wind_field_transition_duration_tooltip"),
		"A direction change creates a new, fixed-orientation noise field and blends the old field into it over this period."));

	ImGui::SeparatorText(T(TKEY("wind_field_travel"), "Gust Travel"));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_advection_multiplier"), "Gust Advection Multiplier"),
		&settings.windFieldGustAdvectionMultiplier, kWindFieldGustAdvectionMultiplierMin,
		kWindFieldGustAdvectionMultiplierMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("wind_field_gust_advection_multiplier_tooltip"),
		"Changes only how quickly gust structures move through world space; it does not increase local air velocity."));
	const std::array<const char*, 3> advectionResponseLabels{
		T(TKEY("wind_field_advection_response_low"), "Low Wind Travel (0.1)"),
		T(TKEY("wind_field_advection_response_medium"), "Medium Wind Travel (0.5)"),
		T(TKEY("wind_field_advection_response_high"), "High Wind Travel (1.0)")
	};
	for (uint32_t index = 0; index < settings.windFieldGustAdvectionResponse.size(); ++index) {
		ImGui::SliderFloat(advectionResponseLabels[index], &settings.windFieldGustAdvectionResponse[index],
			kWindResponseMin, kWindResponseMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		Tooltip(T(TKEY("wind_field_advection_response_tooltip"),
			"Sets gust travel speed at low, medium, and high wind. Values between these points are interpolated; zero wind remains stationary."));
	}

	ImGui::SeparatorText(T(TKEY("wind_field_shape"), "Gust Shape"));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_scale"), "Gust Along-Wind Scale"), &settings.windFieldGustScale,
		kWindFieldGustScaleMin, kWindFieldGustScaleMax, "%.0f units",
		ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
	Tooltip(T(TKEY("wind_field_gust_scale_tooltip"), "Controls gust thickness along the wind direction."));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_crosswind_scale"), "Gust Crosswind Scale"),
		&settings.windFieldGustCrosswindScale, kWindFieldGustCrosswindScaleMin, kWindFieldGustCrosswindScaleMax,
		"%.0f units", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
	Tooltip(T(TKEY("wind_field_gust_crosswind_scale_tooltip"),
		"Controls gust length across the wind direction; lower values produce shorter, more compact blobs."));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_coverage"), "Gust Coverage"), &settings.windFieldGustCoverage,
		kWindFieldGustCoverageMin, kWindFieldGustCoverageMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("wind_field_gust_coverage_tooltip"),
		"Controls how much of the field contains gust regions; lower values create larger calm gaps."));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_edge_softness"), "Gust Edge Softness"), &settings.windFieldGustEdgeSoftness,
		kWindFieldGustEdgeSoftnessMin, kWindFieldGustEdgeSoftnessMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("wind_field_gust_edge_softness_tooltip"),
		"Controls the width of the transition between calm gaps and gust regions."));
	ImGui::SliderFloat(T(TKEY("wind_field_gust_amplitude"), "Gust Amplitude"), &settings.windFieldGustAmplitude,
		kWindFieldGustAmplitudeMin, kWindFieldGustAmplitudeMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("wind_field_gust_amplitude_tooltip"),
		"Fractional velocity deviation around the mean; 0.35 produces a 0.65x to 1.35x range."));

	ImGui::Checkbox(T(TKEY("enable_wind_field_gust_distortion"), "Evolve Gust Shape"), &settings.enableWindFieldGustDistortion);
	Tooltip(T(TKEY("enable_wind_field_gust_distortion_tooltip"),
		"Animates internal gust shapes while the field travels instead of translating a fixed pattern."));
	{
		auto disabled = Util::DisableGuard(!settings.enableWindFieldGustDistortion);
		ImGui::SliderFloat(T(TKEY("wind_field_gust_distortion_strength"), "Gust Distortion Strength"),
			&settings.windFieldGustDistortionStrength, kWindFieldGustDistortionStrengthMin,
			kWindFieldGustDistortionStrengthMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("wind_field_gust_distortion_scale"), "Gust Distortion Size"),
			&settings.windFieldGustDistortionScale, kWindFieldGustDistortionScaleMin,
			kWindFieldGustDistortionScaleMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("wind_field_gust_distortion_speed"), "Gust Distortion Rate"),
			&settings.windFieldGustDistortionSpeed, kWindFieldGustDistortionSpeedMin,
			kWindFieldGustDistortionSpeedMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
	}
}

void Wind::DrawWindEffectsSettings()
{
	if (!Util::BeginPillTabItem(T(TKEY("tab_wind_effects"), "Wind Effects")))
		return;

	ImGui::SeparatorText(T(TKEY("transient_field_coverage"), "Transient Field Coverage"));
	ImGui::Checkbox(T(TKEY("process_mid_range_transients"), "Process Mid Transients"), &settings.processMidRangeTransients);
	Tooltip(T(TKEY("process_mid_range_transients_tooltip"),
		"Lets gusts from shouts, spells and impacts move grass in the Mid spring ring. Ambient wind and gusts are unaffected."));
	ImGui::Checkbox(T(TKEY("process_far_range_transients"), "Process Far Transients"), &settings.processFarRangeTransients);
	Tooltip(T(TKEY("process_far_range_transients_tooltip"),
		"Lets gusts from shouts, spells and impacts move grass in the Far spring ring. Ambient wind and gusts are unaffected."));

	ImGui::SeparatorText(T(TKEY("configured_wind_effects"), "Configured Wind Effects"));
	if (Util::BeginPillTabBar("##WindEffectTabs")) {
		for (auto& effect : windEffects) {
			const auto effectId = effect->GetId();
			const auto displayName = effect->GetDisplayName();
			ImGui::PushID(effectId.data(), effectId.data() + effectId.size());
			if (Util::BeginPillTabItem(displayName.c_str())) {
				effect->DrawSettings();
				Util::EndPillTabItem();
			}
			ImGui::PopID();
		}
		Util::EndPillTabBar();
	}

	Util::EndPillTabItem();
}

void Wind::DrawTreeSettings()
{
	if (!Util::BeginPillTabItem(T(TKEY("tab_trees"), "Trees")))
		return;

	ImGui::Checkbox(T(TKEY("enable_trunk_bend"), "Enable Trunk Bend"), &settings.enableTrunkBend);
	Tooltip(T(TKEY("enable_trunk_bend_tooltip"), "Bends loaded trees from their crown with the gust field and transient gusts, in shadows and depth too. Tree LOD keeps Tree Wind's sway."));
	{
		auto disabled = Util::DisableGuard(!settings.enableTrunkBend);
		ImGui::SeparatorText(T(TKEY("trunk_wind_response"), "Tree Response"));
		ImGui::SliderFloat(T(TKEY("trunk_wind_bend_sensitivity"), "Trunk Wind Sensitivity"), &settings.trunkWindBendSensitivity,
			kTrunkWindSensitivityMin, kTrunkWindSensitivityMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		Tooltip(T(TKEY("trunk_wind_bend_sensitivity_tooltip"), "Scales how far every tree bends for a given wind. Each tree uses the same default response."));
		ImGui::SliderFloat(T(TKEY("tree_wind_gust_scale"), "Tree Gust Scale"), &settings.treeWindGustScale,
			kTreeWindGustScaleMin, kTreeWindGustScaleMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
		Tooltip(T(TKEY("tree_wind_gust_scale_tooltip"), "Scales gust variation only for trees. Grass keeps the full shared gust amplitude."));
		ImGui::SliderFloat(T(TKEY("tree_wind_gust_soft_limit"), "Tree Gust Soft Limit"), &settings.treeWindGustSoftLimit,
			kTreeWindGustSoftLimitMin, kTreeWindGustSoftLimitMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		Tooltip(T(TKEY("tree_wind_gust_soft_limit_tooltip"), "Smoothly compresses only the strongest tree gust peaks instead of clipping them. Set to 0 to disable."));
		ImGui::SliderFloat(T(TKEY("tree_wind_spring_frequency"), "Tree Spring Frequency"), &settings.treeWindSpringFrequency,
			kTreeWindSpringFrequencyMin, kTreeWindSpringFrequencyMax, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
		ImGui::SliderFloat(T(TKEY("tree_wind_spring_damping"), "Tree Spring Damping"), &settings.treeWindSpringDamping,
			kTreeWindSpringDampingMin, kTreeWindSpringDampingMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SliderFloat(T(TKEY("tree_transient_spring_frequency"), "Transient Rebound Frequency"), &settings.treeTransientSpringFrequency,
			kTreeTransientSpringFrequencyMin, kTreeTransientSpringFrequencyMax, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_Logarithmic);
		ImGui::SliderFloat(T(TKEY("tree_transient_spring_damping"), "Transient Rebound Damping"), &settings.treeTransientSpringDamping,
			kTreeTransientSpringDampingMin, kTreeTransientSpringDampingMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
		ImGui::SeparatorText(T(TKEY("tree_leaf_flutter"), "Leaf Flutter"));
		ImGui::SliderFloat(T(TKEY("tree_leaf_base_wind_flutter_gain"), "Base Wind Flutter Gain"), &settings.treeLeafBaseWindFlutterGain,
			kTreeLeafBaseWindFlutterGainMin, kTreeLeafBaseWindFlutterGainMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
		Tooltip(T(TKEY("tree_leaf_base_wind_flutter_gain_tooltip"), "Leaf animation strength driven by the shared base wind, replacing Skyrim's own leaf wind on bending trees."));
	}
	Util::EndPillTabItem();
}

void Wind::DrawGrassTransientSettings()
{
	ImGui::SliderFloat(T(TKEY("grass_transient_bend_strength"), "Transient Bend Strength"),
		&settings.grassTransientBendStrength, kGrassWindResponseMin, kGrassWindResponseMax,
		"%.1f deg/unit", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("grass_transient_bend_strength_tooltip"),
		"Controls bending from shouts, spells and other wind impulses independently of ambient Bend Strength. Zero disables their bend input without disabling their flutter."));
	ImGui::SliderFloat(T(TKEY("grass_transient_flutter_strength"), "Grass Impulse Flutter"),
		&settings.grassTransientFlutterStrength, kGrassTransientFlutterStrengthMin,
		kGrassTransientFlutterStrengthMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("grass_transient_flutter_strength_tooltip"),
		"Controls the separate flutter oscillation excited by shouts and impacts. Zero disables it without changing ambient flutter or spring bending."));
	ImGui::SliderFloat(T(TKEY("grass_transient_flutter_frequency"), "Grass Impulse Flutter Rate"),
		&settings.grassTransientFlutterFrequency, kGrassTransientFlutterFrequencyMin,
		kGrassTransientFlutterFrequencyMax, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("grass_transient_flutter_frequency_tooltip"),
		"Sets the rate of the separate impulse flutter oscillation; it does not change ambient gust flutter."));
	ImGui::SliderFloat(T(TKEY("grass_transient_flutter_half_life"), "Flutter Decay Half-Life"),
		&settings.grassTransientFlutterHalfLife, kGrassTransientFlutterHalfLifeMin, kGrassTransientFlutterHalfLifeMax,
		"%.2f s", ImGuiSliderFlags_AlwaysClamp);
	Tooltip(T(TKEY("grass_transient_flutter_half_life_tooltip"),
		"Time for the extra flutter amplitude to halve after an impulse stops driving it. This does not change the wind event's own duration."));
	ImGui::TextWrapped("%s", T(TKEY("grass_transient_shared_settings"),
								 "Maximum Bend Angle, Downward Wind Bend Share, Physical Spring, and overall Flutter Strength are shared with ambient grass wind. Event size, strength, and duration are configured under Wind Effects."));
}

void Wind::DrawGrassWindSettings()
{
	if (!Util::BeginPillTabItem(T(TKEY("tab_grass"), "Grass")))
		return;

	ImGui::Checkbox(T(TKEY("enable_ambient_grass_wind"), "Enable Ambient Grass Wind"), &settings.enableAmbientGrassWind);
	Tooltip(T(TKEY("enable_ambient_grass_wind_tooltip"), "Drives grass from the gust field and the spring. Off, grass keeps Skyrim's own wind."));
	ImGui::Checkbox(T(TKEY("enable_grass_wind_spring"), "Enable Physical Spring"), &settings.enableGrassWindSpring);
	Tooltip(T(TKEY("enable_grass_wind_spring_tooltip"), "Adds spring inertia and rebound to the grass wind response. Disable for an immediate response while keeping bend and flutter active."));
	ImGui::Checkbox(T(TKEY("enable_grass_wind_spring_bend"), "Enable Wind Bend"), &settings.enableGrassWindSpringBend);
	Tooltip(T(TKEY("enable_grass_wind_spring_bend_tooltip"), "Disable broad wind bending while keeping the custom gust-driven flutter active, so flutter can be tested by itself."));
	ImGui::Checkbox(T(TKEY("override_trunk_wind_intensity"), "Override Vanilla Wind Intensity"), &settings.overrideTrunkWindIntensity);
	{
		auto disabled = Util::DisableGuard(!settings.overrideTrunkWindIntensity);
		ImGui::SliderFloat(T(TKEY("trunk_wind_intensity"), "Vanilla Wind Intensity"), &settings.trunkWindIntensityOverride,
			kTrunkWindIntensityMin, kTrunkWindIntensityMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
	}
	Tooltip(T(TKEY("trunk_wind_intensity_tooltip"), "Scales Skyrim's own grass motion, used beyond the spring rings or with Ambient Grass Wind off, and the gust flutter inside them."));
	if (Util::Button(T(TKEY("reset_grass_wind_settings"), "Reset Grass Settings")))
		ResetGrassWindSettings();

	{
		auto disabled = Util::DisableGuard(!settings.enableAmbientGrassWind);
		if (Util::BeginPillTabBar("##GrassResponseTabs")) {
			if (Util::BeginPillTabItem(T(TKEY("tab_grass_ambient"), "Ambient and Shared"))) {
				ImGui::SliderFloat(T(TKEY("grass_wind_response"), "Bend Strength"), &settings.grassWindResponse,
					kGrassWindResponseMin, kGrassWindResponseMax, "%.0f deg/unit", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_response_tooltip"), "Controls how strongly sampled ambient wind velocity bends the grass."));
				ImGui::SliderFloat(T(TKEY("grass_wind_maximum_tilt"), "Maximum Bend Angle"), &settings.grassWindMaximumTilt,
					kGrassWindMaximumTiltMin, kGrassWindMaximumTiltMax, "%.0f deg", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_maximum_tilt_tooltip"), "Limits how far a grass blade can lean from upright."));
				float compressionToBendPercent = settings.grassWindCompressionToBend * 100.0f;
				if (ImGui::SliderFloat(T(TKEY("grass_wind_compression_to_bend"), "Downward Wind Bend Share"),
						&compressionToBendPercent, kGrassWindCompressionToBendMin * 100.0f,
						kGrassWindCompressionToBendMax * 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
					settings.grassWindCompressionToBend = compressionToBendPercent * 0.01f;
				Tooltip(T(TKEY("grass_wind_compression_to_bend_tooltip"),
					"Zero uses vertical compression; 100% converts the same downward-wind response into additional directional bending, limited by Maximum Bend Angle."));

				ImGui::SeparatorText(T(TKEY("grass_wind_spring"), "Physical Spring"));
				{
					auto springDisabled = Util::DisableGuard(!settings.enableGrassWindSpring);
					ImGui::SliderFloat(T(TKEY("grass_wind_spring_frequency"), "Natural Frequency"),
						&settings.grassWindSpringFrequency, kGrassWindSpringFrequencyMin,
						kGrassWindSpringFrequencyMax, "%.2f Hz", ImGuiSliderFlags_AlwaysClamp);
					Tooltip(T(TKEY("grass_wind_spring_frequency_tooltip"),
						"Controls how quickly blades react and rebound. Lower values feel heavier; higher values feel stiffer."));
					ImGui::SliderFloat(T(TKEY("grass_wind_spring_damping"), "Damping Ratio"),
						&settings.grassWindSpringDamping, kGrassWindSpringDampingMin,
						kGrassWindSpringDampingMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
					Tooltip(T(TKEY("grass_wind_spring_damping_tooltip"),
						"Below one allows a natural rebound; one is critically damped; above one settles without overshoot."));
				}

				ImGui::SeparatorText(T(TKEY("grass_wind_spring_rings"), "Spring Rings"));
				const std::array<const char*, kGrassWindSpringQualityRangeCount> textureSizeLabels{
					T(TKEY("grass_wind_spring_near_texture_size"), "Near Field Texture Size"),
					T(TKEY("grass_wind_spring_mid_texture_size"), "Mid Field Texture Size"),
					T(TKEY("grass_wind_spring_far_texture_size"), "Far Field Texture Size")
				};
				const std::array<const char*, kGrassWindSpringQualityRangeCount> distanceLabels{
					T(TKEY("grass_wind_spring_near_distance"), "Near Range End"),
					T(TKEY("grass_wind_spring_mid_distance"), "Mid Range End"),
					T(TKEY("grass_wind_spring_far_distance"), "Far Range End")
				};
				for (uint32_t index = 0; index < kGrassWindSpringQualityRangeCount; ++index) {
					ImGui::PushID(static_cast<int>(index));
					TextureSizeCombo(textureSizeLabels[index], settings.grassWindSpringQuality[index].textureSize);
					ImGui::SliderFloat(distanceLabels[index], &settings.grassWindSpringQuality[index].maxDistance,
						kGrassWindSpringDistanceMin, kGrassWindSpringDistanceMax, "%.0f units", ImGuiSliderFlags_AlwaysClamp);
					Tooltip(T(TKEY("grass_wind_spring_quality_tooltip"),
						"Each field covers a radial quality range. The next range begins where the previous range ends; grass beyond the far range uses Skyrim's own wind."));
					ImGui::PopID();
				}
				for (uint32_t index = 1; index < kGrassWindSpringQualityRangeCount; ++index)
					settings.grassWindSpringQuality[index].maxDistance =
						std::max(settings.grassWindSpringQuality[index].maxDistance, settings.grassWindSpringQuality[index - 1].maxDistance);

				ImGui::SeparatorText(T(TKEY("grass_wind_flutter"), "Flutter"));
				ImGui::SliderFloat(T(TKEY("grass_wind_sensitivity"), "Flutter Wind Sensitivity"), &settings.grassWindSensitivity,
					kGrassWindSensitivityMin, kGrassWindSensitivityMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_sensitivity_tooltip"), "Scales sampled wind speed before evaluating the low, medium, and high flutter response."));
				ImGui::SliderFloat(T(TKEY("grass_wind_flutter_strength"), "Flutter Strength"), &settings.grassWindFlutterStrength,
					kGrassWindFlutterStrengthMin, kGrassWindFlutterStrengthMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_flutter_strength_tooltip"),
					"Scales both ambient and transient blade flutter. Use Grass Impulse Flutter in Transients to adjust only the transient contribution."));
				ImGui::SliderFloat(T(TKEY("grass_wind_flutter_frequency"), "Flutter Frequency"), &settings.grassWindFlutterFrequency,
					kGrassWindFlutterFrequencyMin, kGrassWindFlutterFrequencyMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_flutter_frequency_tooltip"),
					"Scales Skyrim's flutter waveform across the shared broad and turbulent gust structure."));
				ImGui::SliderFloat(T(TKEY("grass_wind_flutter_gust_influence"), "Flutter Gust Influence"), &settings.grassWindFlutterGustInfluence,
					kGrassWindFlutterGustInfluenceMin, kGrassWindFlutterGustInfluenceMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_flutter_gust_influence_tooltip"),
					"Controls how strongly local peaks and troughs in the traveling gust field modulate flutter."));
				ImGui::SliderFloat(T(TKEY("grass_wind_flutter_wave_scale"), "Flutter Wave Scale"), &settings.grassWindFlutterWaveScale,
					kGrassWindFlutterWaveScaleMin, kGrassWindFlutterWaveScaleMax, "%.2fx", ImGuiSliderFlags_AlwaysClamp);
				Tooltip(T(TKEY("grass_wind_flutter_wave_scale_tooltip"),
					"Controls the spatial density of traveling flutter waves. Lower values give broader waves so nearby grass flutters together; higher values give smaller waves that vary more across the landscape."));
				const std::array<const char*, 3> flutterAmplitudeResponseLabels{
					T(TKEY("grass_wind_flutter_amplitude_low"), "Low Wind Flutter (0.1)"),
					T(TKEY("grass_wind_flutter_amplitude_medium"), "Medium Wind Flutter (0.5)"),
					T(TKEY("grass_wind_flutter_amplitude_high"), "High Wind Flutter (1.0)")
				};
				for (uint32_t index = 0; index < settings.grassWindFlutterAmplitudeResponse.size(); ++index) {
					ImGui::SliderFloat(flutterAmplitudeResponseLabels[index], &settings.grassWindFlutterAmplitudeResponse[index],
						kGrassWindFlutterAmplitudeResponseMin, kGrassWindFlutterAmplitudeResponseMax, "%.2f", ImGuiSliderFlags_AlwaysClamp);
					Tooltip(T(TKEY("grass_wind_flutter_amplitude_response_tooltip"),
						"Multiplies the existing flutter at low, medium, and high local wind without changing its waveform or gust motion."));
				}
				Util::EndPillTabItem();
			}
			if (Util::BeginPillTabItem(T(TKEY("tab_grass_transients"), "Transients"))) {
				DrawGrassTransientSettings();
				Util::EndPillTabItem();
			}
			Util::EndPillTabBar();
		}
	}

	Util::EndPillTabItem();
}

void Wind::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	ImGui::Checkbox(T(TKEY("debug_use_real_speed"), "Use Weather Wind Speed"), &runtimeState.useRealSpeed);
	Tooltip(T(TKEY("debug_use_real_speed_tooltip"), "Off, the override below drives air speed and gust travel. Not saved."));
	if (ImGui::SliderFloat(T(TKEY("debug_override_speed"), "Override Speed"), &runtimeState.overrideSpeed, 0.0f, 2.0f, "%.3f"))
		runtimeState.useRealSpeed = false;
	if (ImGui::Checkbox(T(TKEY("debug_use_real_direction"), "Use Weather Wind Direction"), &runtimeState.useRealDirection) &&
		!runtimeState.useRealDirection) {
		const float currentDirectionDegrees = DirectX::XMConvertToDegrees(std::atan2(windFieldCurrent.direction.y, windFieldCurrent.direction.x));
		runtimeState.pendingDirectionDegrees = currentDirectionDegrees;
		runtimeState.appliedDirectionDegrees = currentDirectionDegrees;
	}
	Tooltip(T(TKEY("debug_use_real_direction_tooltip"), "Off, Apply Direction sets a fixed field direction, to watch a direction blend. Not saved."));
	ImGui::SliderFloat(T(TKEY("debug_target_direction"), "Target Direction"), &runtimeState.pendingDirectionDegrees, -180.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
	if (Util::Button(T(TKEY("debug_apply_direction"), "Apply Direction"))) {
		runtimeState.appliedDirectionDegrees = runtimeState.pendingDirectionDegrees;
		runtimeState.useRealDirection = false;
	}

	ImGui::SeparatorText(T(TKEY("debug_live_values"), "Live Values"));
	const float ambientDirectionDegrees = DirectX::XMConvertToDegrees(std::atan2(ambientWindVelocity.y, ambientWindVelocity.x));
	ImGui::Text(T(TKEY("debug_weather_wind"), "Weather wind: %.3f at %.1f deg"), ambientWindVelocity.Length(), ambientDirectionDegrees);
	ImGui::Text(T(TKEY("debug_field_speed"), "Field speed: %.3f, direction (%.3f, %.3f)"), windFieldCurrent.speed, windFieldCurrent.direction.x, windFieldCurrent.direction.y);
	ImGui::Text(T(TKEY("debug_advection"), "Gust advection: %.1f units/s, travelled %.0f units"), windFieldAdvectionSpeed, windFieldCurrent.travelDistance);
	if (windFieldTransitionActive)
		ImGui::Text(T(TKEY("debug_transition"), "Direction blend: %.0f%%"), windFieldTransitionBlend * 100.0f);
	if (auto* player = RE::PlayerCharacter::GetSingleton()) {
		const auto position = player->GetPosition();
		const auto sample = SampleWind(float3{ position.x, position.y, position.z });
		ImGui::Text(T(TKEY("debug_player_sample"), "At the player: wind %.3f, gust %.2f, transient %.2f"), sample.velocity.Length(), sample.ambientGust, sample.transientImpulse);
	}
	{
		const std::lock_guard lock(transientWindImpulseMutex);
		ImGui::Text(T(TKEY("debug_transients"), "Transient sources: %u of %u"), activeTransientWindImpulseCount, static_cast<uint32_t>(WindField::kTransientImpulseCapacity));
	}
	ImGui::Text(T(TKEY("debug_spring_rings"), "Spring rings running: near %s, mid %s, far %s"),
		grassState.springFieldAvailable[0] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"),
		grassState.springFieldAvailable[1] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"),
		grassState.springFieldAvailable[2] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"));
	if (!grassState.springComputeShader && settings.enableAmbientGrassWind && grassState.lastUpdateFrame != UINT32_MAX)
		ImGui::TextColored(Menu::GetSingleton()->GetTheme().StatusPalette.Warning, "%s", T(TKEY("debug_spring_shader_failed"), "The spring compute shader did not compile; grass uses Skyrim's own wind."));

	double totalSpringMemoryMiB = 0.0;
	for (uint32_t index = 0; index < kGrassWindSpringQualityRangeCount; ++index) {
		const uint32_t textureSize = SanitizeGrassWindSpringTextureSize(settings.grassWindSpringQuality[index].textureSize);
		totalSpringMemoryMiB += static_cast<double>(textureSize) * textureSize * kGrassWindSpringTextureCount * kGrassWindSpringBytesPerPixel / kBytesPerMiB;
	}
	ImGui::Text(T(TKEY("debug_spring_memory"), "Spring textures: %.2f MiB"), totalSpringMemoryMiB);
	ImGui::Text(T(TKEY("debug_tree_draws"), "Bending tree draws last frame: %u"), treeState.bentDrawsLastFrame);
	ImGui::Text(T(TKEY("debug_tree_rings"), "Tree rings running: near %s, mid %s, far %s"),
		treeState.springFieldAvailable[0] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"),
		treeState.springFieldAvailable[1] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"),
		treeState.springFieldAvailable[2] ? T(TKEY("debug_yes"), "yes") : T(TKEY("debug_no"), "no"));
}

#undef I18N_KEY_PREFIX
