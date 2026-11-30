#include "Wind.h"

#include "Features/Wind/WindEffects/DragonWind.h"
#include "Features/Wind/WindEffects/ExplosionWindRouter.h"
#include "Features/Wind/WindEffects/FusRoDahWind.h"
#include "Features/Wind/WindEffects/HeavyImpactWindRouter.h"
#include "Features/Wind/WindEffects/SpellShoutWindRouter.h"
#include "Features/Wind/WindEffects/StormCallWindRouter.h"
#include "Features/Wind/WindMath.h"
#include "Globals.h"
#include "State.h"
#include "Utils/Game.h"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace WindSettingsLimits;

namespace
{
	constexpr uint32_t kNearTransientFieldMask = 1u << 0u;
	constexpr uint32_t kMidTransientFieldMask = 1u << 1u;
	constexpr uint32_t kFarTransientFieldMask = 1u << 2u;

	float GetFrameTime()
	{
		const bool gamePaused = globals::game::ui && globals::game::ui->GameIsPaused();
		const float frameTime = RE::GetSecondsSinceLastFrame();
		return gamePaused || !std::isfinite(frameTime) ? 0.0f : std::max(frameTime, 0.0f);
	}

	// Effect routers read actor 3D (magic nodes, aim), so they run inside the engine's main update, not at Present.
	struct MainUpdate_UpdateWindEffects
	{
		static void thunk()
		{
			func();
			auto& wind = globals::features::wind;
			if (wind.loaded)
				wind.UpdateWindEffects(GetFrameTime());
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};
}

Wind::Wind()
{
	windEffects.emplace_back(std::make_unique<FusRoDahWind>());
	windEffects.emplace_back(std::make_unique<DragonWind>());
	windEffects.emplace_back(std::make_unique<SpellShoutWindRouter>());
	windEffects.emplace_back(std::make_unique<ExplosionWindRouter>());
	windEffects.emplace_back(std::make_unique<StormCallWindRouter>());
	windEffects.emplace_back(std::make_unique<HeavyImpactWindRouter>());
}

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	Wind::Settings::GrassWindSpringQualityRange,
	textureSize,
	maxDistance)

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	Wind::Settings,
	enableTrunkBend,
	trunkWindBendSensitivity,
	treeLeafBaseWindFlutterGain,
	treeWindGustScale,
	treeWindGustSoftLimit,
	treeWindSpringFrequency,
	treeWindSpringDamping,
	treeTransientSpringFrequency,
	treeTransientSpringDamping,
	overrideTrunkWindIntensity,
	trunkWindIntensityOverride,
	windFieldGustScale,
	windFieldGustCrosswindScale,
	windFieldGustAmplitude,
	windFieldGustAdvectionMultiplier,
	windFieldGustAdvectionResponse,
	windFieldGustCoverage,
	windFieldGustEdgeSoftness,
	enableWindFieldGustDistortion,
	windFieldGustDistortionStrength,
	windFieldGustDistortionScale,
	windFieldGustDistortionSpeed,
	windFieldDirectionTransitionDuration,
	processMidRangeTransients,
	processFarRangeTransients,
	grassTransientBendStrength,
	grassTransientFlutterHalfLife,
	grassTransientFlutterStrength,
	grassTransientFlutterFrequency,
	enableAmbientGrassWind,
	enableGrassWindSpring,
	enableGrassWindSpringBend,
	grassWindResponse,
	grassWindSensitivity,
	grassWindMaximumTilt,
	grassWindCompressionToBend,
	grassWindSpringFrequency,
	grassWindSpringDamping,
	grassWindSpringQuality,
	grassWindFlutterStrength,
	grassWindFlutterFrequency,
	grassWindFlutterGustInfluence,
	grassWindFlutterWaveScale,
	grassWindFlutterAmplitudeResponse)

void Wind::SanitizeSettings(Settings& a_settings)
{
	const Settings defaults{};
	a_settings.trunkWindBendSensitivity = Util::ClampFiniteRange(a_settings.trunkWindBendSensitivity,
		kTrunkWindSensitivityMin, kTrunkWindSensitivityMax, defaults.trunkWindBendSensitivity);
	a_settings.treeLeafBaseWindFlutterGain = Util::ClampFiniteRange(a_settings.treeLeafBaseWindFlutterGain,
		kTreeLeafBaseWindFlutterGainMin, kTreeLeafBaseWindFlutterGainMax, defaults.treeLeafBaseWindFlutterGain);
	a_settings.treeWindGustScale = Util::ClampFiniteRange(a_settings.treeWindGustScale,
		kTreeWindGustScaleMin, kTreeWindGustScaleMax, defaults.treeWindGustScale);
	a_settings.treeWindGustSoftLimit = Util::ClampFiniteRange(a_settings.treeWindGustSoftLimit,
		kTreeWindGustSoftLimitMin, kTreeWindGustSoftLimitMax, defaults.treeWindGustSoftLimit);
	a_settings.treeWindSpringFrequency = Util::ClampFiniteRange(a_settings.treeWindSpringFrequency,
		kTreeWindSpringFrequencyMin, kTreeWindSpringFrequencyMax, defaults.treeWindSpringFrequency);
	a_settings.treeWindSpringDamping = Util::ClampFiniteRange(a_settings.treeWindSpringDamping,
		kTreeWindSpringDampingMin, kTreeWindSpringDampingMax, defaults.treeWindSpringDamping);
	a_settings.treeTransientSpringFrequency = Util::ClampFiniteRange(a_settings.treeTransientSpringFrequency,
		kTreeTransientSpringFrequencyMin, kTreeTransientSpringFrequencyMax, defaults.treeTransientSpringFrequency);
	a_settings.treeTransientSpringDamping = Util::ClampFiniteRange(a_settings.treeTransientSpringDamping,
		kTreeTransientSpringDampingMin, kTreeTransientSpringDampingMax, defaults.treeTransientSpringDamping);
	a_settings.windFieldGustScale = Util::ClampFiniteRange(a_settings.windFieldGustScale,
		kWindFieldGustScaleMin, kWindFieldGustScaleMax, defaults.windFieldGustScale);
	a_settings.windFieldGustCrosswindScale = Util::ClampFiniteRange(a_settings.windFieldGustCrosswindScale,
		kWindFieldGustCrosswindScaleMin, kWindFieldGustCrosswindScaleMax, defaults.windFieldGustCrosswindScale);
	a_settings.windFieldGustAmplitude = Util::ClampFiniteRange(a_settings.windFieldGustAmplitude,
		kWindFieldGustAmplitudeMin, kWindFieldGustAmplitudeMax, defaults.windFieldGustAmplitude);
	a_settings.windFieldGustAdvectionMultiplier = Util::ClampFiniteRange(a_settings.windFieldGustAdvectionMultiplier,
		kWindFieldGustAdvectionMultiplierMin, kWindFieldGustAdvectionMultiplierMax, defaults.windFieldGustAdvectionMultiplier);
	a_settings.windFieldGustCoverage = Util::ClampFiniteRange(a_settings.windFieldGustCoverage,
		kWindFieldGustCoverageMin, kWindFieldGustCoverageMax, defaults.windFieldGustCoverage);
	a_settings.windFieldGustEdgeSoftness = Util::ClampFiniteRange(a_settings.windFieldGustEdgeSoftness,
		kWindFieldGustEdgeSoftnessMin, kWindFieldGustEdgeSoftnessMax, defaults.windFieldGustEdgeSoftness);
	a_settings.windFieldGustDistortionStrength = Util::ClampFiniteRange(a_settings.windFieldGustDistortionStrength,
		kWindFieldGustDistortionStrengthMin, kWindFieldGustDistortionStrengthMax, defaults.windFieldGustDistortionStrength);
	a_settings.windFieldGustDistortionScale = Util::ClampFiniteRange(a_settings.windFieldGustDistortionScale,
		kWindFieldGustDistortionScaleMin, kWindFieldGustDistortionScaleMax, defaults.windFieldGustDistortionScale);
	a_settings.windFieldGustDistortionSpeed = Util::ClampFiniteRange(a_settings.windFieldGustDistortionSpeed,
		kWindFieldGustDistortionSpeedMin, kWindFieldGustDistortionSpeedMax, defaults.windFieldGustDistortionSpeed);
	for (uint32_t index = 0; index < a_settings.windFieldGustAdvectionResponse.size(); ++index)
		a_settings.windFieldGustAdvectionResponse[index] = Util::ClampFiniteRange(
			a_settings.windFieldGustAdvectionResponse[index], kWindResponseMin, kWindResponseMax,
			defaults.windFieldGustAdvectionResponse[index]);
	a_settings.windFieldDirectionTransitionDuration = Util::ClampFiniteRange(a_settings.windFieldDirectionTransitionDuration,
		kWindFieldDirectionTransitionDurationMin, kWindFieldDirectionTransitionDurationMax,
		defaults.windFieldDirectionTransitionDuration);
	a_settings.grassTransientFlutterStrength = Util::ClampFiniteRange(a_settings.grassTransientFlutterStrength,
		kGrassTransientFlutterStrengthMin, kGrassTransientFlutterStrengthMax, defaults.grassTransientFlutterStrength);
	a_settings.grassTransientFlutterFrequency = Util::ClampFiniteRange(a_settings.grassTransientFlutterFrequency,
		kGrassTransientFlutterFrequencyMin, kGrassTransientFlutterFrequencyMax, defaults.grassTransientFlutterFrequency);
	SanitizeGrassWindSettings(a_settings);
}

uint32_t Wind::SanitizeGrassWindSpringTextureSize(uint32_t a_textureSize)
{
	return *std::min_element(kGrassWindSpringTextureSizes.begin(), kGrassWindSpringTextureSizes.end(),
		[a_textureSize](uint32_t a_left, uint32_t a_right) {
			return std::abs(static_cast<int64_t>(a_left) - a_textureSize) <
		           std::abs(static_cast<int64_t>(a_right) - a_textureSize);
		});
}

void Wind::SanitizeGrassWindSettings(Settings& a_settings)
{
	const Settings defaults{};
	a_settings.trunkWindIntensityOverride = Util::ClampFiniteRange(a_settings.trunkWindIntensityOverride, kTrunkWindIntensityMin, kTrunkWindIntensityMax, defaults.trunkWindIntensityOverride);
	a_settings.grassTransientBendStrength = Util::ClampFiniteRange(a_settings.grassTransientBendStrength, kGrassWindResponseMin, kGrassWindResponseMax, defaults.grassTransientBendStrength);
	a_settings.grassTransientFlutterHalfLife = Util::ClampFiniteRange(a_settings.grassTransientFlutterHalfLife, kGrassTransientFlutterHalfLifeMin, kGrassTransientFlutterHalfLifeMax, defaults.grassTransientFlutterHalfLife);
	a_settings.grassWindResponse = Util::ClampFiniteRange(a_settings.grassWindResponse, kGrassWindResponseMin, kGrassWindResponseMax, defaults.grassWindResponse);
	a_settings.grassWindSensitivity = Util::ClampFiniteRange(a_settings.grassWindSensitivity, kGrassWindSensitivityMin, kGrassWindSensitivityMax, defaults.grassWindSensitivity);
	a_settings.grassWindMaximumTilt = Util::ClampFiniteRange(a_settings.grassWindMaximumTilt, kGrassWindMaximumTiltMin, kGrassWindMaximumTiltMax, defaults.grassWindMaximumTilt);
	a_settings.grassWindCompressionToBend = Util::ClampFiniteRange(a_settings.grassWindCompressionToBend, kGrassWindCompressionToBendMin, kGrassWindCompressionToBendMax, defaults.grassWindCompressionToBend);
	a_settings.grassWindSpringFrequency = Util::ClampFiniteRange(a_settings.grassWindSpringFrequency, kGrassWindSpringFrequencyMin, kGrassWindSpringFrequencyMax, defaults.grassWindSpringFrequency);
	a_settings.grassWindSpringDamping = Util::ClampFiniteRange(a_settings.grassWindSpringDamping, kGrassWindSpringDampingMin, kGrassWindSpringDampingMax, defaults.grassWindSpringDamping);
	for (uint32_t index = 0; index < kGrassWindSpringQualityRangeCount; ++index) {
		a_settings.grassWindSpringQuality[index].textureSize =
			SanitizeGrassWindSpringTextureSize(a_settings.grassWindSpringQuality[index].textureSize);
		a_settings.grassWindSpringQuality[index].maxDistance = Util::ClampFiniteRange(
			a_settings.grassWindSpringQuality[index].maxDistance,
			kGrassWindSpringDistanceMin,
			kGrassWindSpringDistanceMax,
			defaults.grassWindSpringQuality[index].maxDistance);
		if (index > 0)
			a_settings.grassWindSpringQuality[index].maxDistance =
				std::max(a_settings.grassWindSpringQuality[index].maxDistance,
					a_settings.grassWindSpringQuality[index - 1].maxDistance);
	}
	a_settings.grassWindFlutterStrength = Util::ClampFiniteRange(a_settings.grassWindFlutterStrength, kGrassWindFlutterStrengthMin, kGrassWindFlutterStrengthMax, defaults.grassWindFlutterStrength);
	a_settings.grassWindFlutterFrequency = Util::ClampFiniteRange(a_settings.grassWindFlutterFrequency, kGrassWindFlutterFrequencyMin, kGrassWindFlutterFrequencyMax, defaults.grassWindFlutterFrequency);
	a_settings.grassWindFlutterGustInfluence = Util::ClampFiniteRange(a_settings.grassWindFlutterGustInfluence, kGrassWindFlutterGustInfluenceMin, kGrassWindFlutterGustInfluenceMax, defaults.grassWindFlutterGustInfluence);
	a_settings.grassWindFlutterWaveScale = Util::ClampFiniteRange(a_settings.grassWindFlutterWaveScale, kGrassWindFlutterWaveScaleMin, kGrassWindFlutterWaveScaleMax, defaults.grassWindFlutterWaveScale);
	for (uint32_t index = 0; index < a_settings.grassWindFlutterAmplitudeResponse.size(); ++index)
		a_settings.grassWindFlutterAmplitudeResponse[index] = Util::ClampFiniteRange(
			a_settings.grassWindFlutterAmplitudeResponse[index], kGrassWindFlutterAmplitudeResponseMin, kGrassWindFlutterAmplitudeResponseMax,
			defaults.grassWindFlutterAmplitudeResponse[index]);
}

void Wind::ResetGrassWindSettings()
{
	const Settings defaults{};
	settings.overrideTrunkWindIntensity = defaults.overrideTrunkWindIntensity;
	settings.trunkWindIntensityOverride = defaults.trunkWindIntensityOverride;
	settings.enableAmbientGrassWind = defaults.enableAmbientGrassWind;
	settings.enableGrassWindSpring = defaults.enableGrassWindSpring;
	settings.enableGrassWindSpringBend = defaults.enableGrassWindSpringBend;
	settings.grassTransientBendStrength = defaults.grassTransientBendStrength;
	settings.grassTransientFlutterHalfLife = defaults.grassTransientFlutterHalfLife;
	settings.grassTransientFlutterStrength = defaults.grassTransientFlutterStrength;
	settings.grassTransientFlutterFrequency = defaults.grassTransientFlutterFrequency;
	settings.grassWindResponse = defaults.grassWindResponse;
	settings.grassWindSensitivity = defaults.grassWindSensitivity;
	settings.grassWindMaximumTilt = defaults.grassWindMaximumTilt;
	settings.grassWindCompressionToBend = defaults.grassWindCompressionToBend;
	settings.grassWindSpringFrequency = defaults.grassWindSpringFrequency;
	settings.grassWindSpringDamping = defaults.grassWindSpringDamping;
	settings.grassWindSpringQuality = defaults.grassWindSpringQuality;
	settings.grassWindFlutterStrength = defaults.grassWindFlutterStrength;
	settings.grassWindFlutterFrequency = defaults.grassWindFlutterFrequency;
	settings.grassWindFlutterGustInfluence = defaults.grassWindFlutterGustInfluence;
	settings.grassWindFlutterWaveScale = defaults.grassWindFlutterWaveScale;
	settings.grassWindFlutterAmplitudeResponse = defaults.grassWindFlutterAmplitudeResponse;
}

uint32_t Wind::GetTransientFieldMask() const
{
	return kNearTransientFieldMask |
	       (settings.processMidRangeTransients ? kMidTransientFieldMask : 0u) |
	       (settings.processFarRangeTransients ? kFarTransientFieldMask : 0u);
}

void Wind::LoadSettings(json& o_json)
{
	settings = o_json;
	const json emptyEffectSettings = json::object();
	const auto windEffectSettings = o_json.find("windEffects");
	const bool hasWindEffectSettings = windEffectSettings != o_json.end() && windEffectSettings->is_object();
	for (auto& effect : windEffects) {
		const std::string effectId(effect->GetId());
		const json* effectSettings = &emptyEffectSettings;
		if (hasWindEffectSettings) {
			const auto found = windEffectSettings->find(effectId);
			if (found != windEffectSettings->end() && found->is_object())
				effectSettings = &*found;
		}
		effect->LoadSettings(*effectSettings);
	}
	SanitizeSettings(settings);
}

void Wind::SaveSettings(json& o_json)
{
	SanitizeSettings(settings);
	o_json = settings;
	json windEffectSettings = json::object();
	for (const auto& effect : windEffects) {
		json effectSettings;
		effect->SaveSettings(effectSettings);
		windEffectSettings[std::string(effect->GetId())] = std::move(effectSettings);
	}
	o_json["windEffects"] = std::move(windEffectSettings);
}

void Wind::RestoreDefaultSettings()
{
	settings = {};
	for (auto& effect : windEffects)
		effect->RestoreDefaultSettings();
}

void Wind::PostPostLoad()
{
	stl::write_thunk_call<MainUpdate_UpdateWindEffects>(Util::MainUpdateCallSite());
	logger::info("[Wind] Installed main update hook");
	InstallTreeHooks();
}

void Wind::DataLoaded()
{
	for (auto& effect : windEffects)
		effect->DataLoaded();
}

void Wind::GameReset()
{
	for (auto& effect : windEffects)
		effect->Reset();
	ClearTransientWindImpulses();
}

void Wind::UpdateWindEffects(float a_frameTime)
{
	for (auto& effect : windEffects)
		effect->Update(a_frameTime);
}

void Wind::Reset()
{
	windFieldTuning.gustAmplitude = settings.windFieldGustAmplitude;
	windFieldTuning.gustScale = settings.windFieldGustScale;
	windFieldTuning.frontAspectRatio = settings.windFieldGustCrosswindScale / std::max(windFieldTuning.gustScale, 1.0f);
	windFieldTuning.gustAdvectionMultiplier = settings.windFieldGustAdvectionMultiplier;
	const float gustThreshold = 1.0f - settings.windFieldGustCoverage;
	const float gustHalfSoftness = settings.windFieldGustEdgeSoftness * 0.5f;
	windFieldTuning.contrastLow = std::clamp(gustThreshold - gustHalfSoftness, 0.0f, 1.0f);
	windFieldTuning.contrastHigh = std::clamp(gustThreshold + gustHalfSoftness, 0.0f, 1.0f);
	windFieldTuning.distortionStrength = settings.enableWindFieldGustDistortion ? settings.windFieldGustDistortionStrength : 0.0f;
	windFieldTuning.distortionScale = settings.windFieldGustDistortionScale;
	windFieldTuning.distortionSpeed = settings.windFieldGustDistortionSpeed;

	const float frameTime = GetFrameTime();
	windFieldFrameTime = frameTime;
	treeState.bentDrawsLastFrame = std::exchange(treeState.bentDrawsThisFrame, 0u);
	UpdateTransientWindImpulses(frameTime);
	UpdateWeatherWind();

	// The debug section can pin the speed or the direction; otherwise both follow the weather.
	const float ambientSpeed = ambientWindVelocity.Length();
	const float speed = runtimeState.useRealSpeed ?
	                        (std::isfinite(ambientSpeed) ? std::max(ambientSpeed, 0.0f) : 0.0f) :
	                        std::max(runtimeState.overrideSpeed, 0.0f);
	float3 direction = windFieldHasPreviousSample ? windFieldCurrent.direction : float3{ 1.0f, 0.0f, 0.0f };
	const float directionLength = std::hypot(ambientWindVelocity.x, ambientWindVelocity.y);
	if (!runtimeState.useRealDirection) {
		const float directionRadians = DirectX::XMConvertToRadians(runtimeState.appliedDirectionDegrees);
		direction = float3{ std::cos(directionRadians), std::sin(directionRadians), 0.0f };
	} else if (std::isfinite(directionLength) && directionLength > 0.0001f) {
		direction = float3{ ambientWindVelocity.x / directionLength, ambientWindVelocity.y / directionLength, 0.0f };
	}
	UpdateWindField(direction, speed, frameTime);
	PublishWindState();
}
