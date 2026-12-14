#pragma once

#include "Utils/FrameLatch.h"

#include "Buffer.h"

#pragma warning(push)
#pragma warning(disable: 4324)

/** @brief Adds dynamic weather-driven wetness, puddle formation, shore wetness, and raindrop effects. */
struct WetnessEffects : Feature
{
private:
	static constexpr std::string_view MOD_ID = "112739";

public:
	virtual inline std::string GetName() override { return "Wetness Effects"; }
	virtual std::string GetDisplayName() override { return T("feature.wetness_effects.name", "Wetness Effects"); }
	/** @brief Returns the short identifier used for file paths and logging. */
	virtual inline std::string GetShortName() override { return "WetnessEffects"; }
	virtual inline std::string GetFeatureModLink() override { return MakeNexusModURL(MOD_ID); }
	virtual inline std::string_view GetShaderDefineName() override { return "WETNESS_EFFECTS"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kWater; }

	/** @brief Returns a summary description and list of key features for the UI. */
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.wetness_effects.description", "Adds realistic wetness effects including rain-based surface wetness, puddle formation, shore wetness, and dynamic raindrop effects for enhanced weather immersion."),
			{ T("feature.wetness_effects.key_feature_1", "Dynamic surface wetness based on weather conditions"),
				T("feature.wetness_effects.key_feature_2", "Realistic puddle formation and shore wetness effects"),
				T("feature.wetness_effects.key_feature_3", "Animated raindrop effects with splashes and ripples"),
				T("feature.wetness_effects.key_feature_4", "Configurable wetness intensity and weather transitions"),
				T("feature.wetness_effects.key_feature_5", "Support for skin wetness and material-specific responses") } };
	};

	bool HasShaderDefine(RE::BSShader::Type) override { return true; };
	virtual std::vector<std::pair<std::string_view, std::string_view>> GetShaderDefineOptions() override;
	bool IsRainFlowCompiled();

	struct Settings
	{
		uint EnableWetnessEffects = true;
		float MaxRainWetness = 1.0f;
		float MaxPuddleWetness = 1.5f;
		float MaxShoreWetness = 1.0f;
		uint ShoreRange = 32;
		float PuddleRadius = 1.0f;
		float PuddleMaxAngle = 0.95f;
		float PuddleMinWetness = 0.85f;
		float MinRainWetness = 0.65f;
		float SkinWetness = 0.95f;
		float WeatherTransitionSpeed = 3.0f;

		// Raindrop fx settings
		uint EnableRaindropFx = true;
		uint EnableSplashes = true;
		uint EnableRipples = true;
		uint EnableVanillaRipples = false;
		float RaindropFxRange = 1000.f;
		float RaindropGridSize = 4.f;
		float RaindropInterval = 1.0f;
		float RaindropChance = 1.0f;
		float SplashesLifetime = 10.0f;
		float SplashesStrength = 1.05f;
		float SplashesMinRadius = .3f;
		float SplashesMaxRadius = .5f;
		float RippleStrength = 1.f;
		float RippleRadius = 1.f;
		float RippleBreadth = .5f;
		float RippleLifetime = .5f;
		float TopDownVisibility = 1.0f;
		float WallRainDensity = 1.0f;
		float WallRainDropSize = 1.0f;
		float WallRainSpeed = 1.0f;
		float WallRainLayering = 1.0f;
		float WallRainNormalStrength = 2.0f;
		float WallRainWetness = 1.0f;
		float WallRainDarkening = 0.65f;
		uint EnableWallRain = false;
		float WallRainTrailLength = 1.0f;

		// Astral, keep on syncs: grass has no puddles, so the whole rain wetness darkens it and left it near black
		// in a downpour. Scales that darkening; 1 is upstream's.
		float GrassWetnessDarkening = 0.3f;
		// Roughness rain pulls grass towards (Open Shaders grass wet roughness).
		float GrassWetnessRoughness = 0.12f;

		// Character rain spots (Open Shaders): water beads, fresh drops and rivulets on actors and held weapons.
		uint EnableCharacterRainSpots = true;
		float CharacterSpotDensity = 1.0f;
		float CharacterSpotRadius = 0.75f;
		float CharacterSpotStrength = 1.0f;
		float CharacterSpotRoughness = 0.1f;
		float CharacterSpotNormalStrength = 0.75f;
		uint CharacterSpotDebug = 0;
		float CharacterCoatIntensity = 5.0f;
		float CharacterWetSheen = 0.55f;
		float CharacterRainActivityMultiplier = 2.5f;
		float CharacterDryTime = 10.0f;
		uint EnableWeaponRainDrops = true;
	};

	/** @brief Stable debug-mode ordering shared by the character-rain UI and frame upload. */
	enum class CharacterDebugMode : std::uint32_t
	{
		Shading,
		Combined,
		Settled,
		Impacts,
		Flow,
		Surfaces,
		Weapons,
		Count
	};

	struct alignas(16) PerFrame
	{
		REX::W32::XMFLOAT4X4 OcclusionViewProj;
		float Time;
		float Raining;
		float Wetness;
		float PuddleWetness;
		Settings settings;
		float CharacterImpactIntensity;
		float CharacterRetainedWetness;
		float SurfaceDrying = 0.0f;      ///< 0 to 1: how strongly sun and open sky reorder drying after rain
		float SurfaceFrost = 0.0f;       ///< 0 to 1: morning frost on faces under the open sky
		float SurfaceLeafLitter = 0.0f;  ///< 0 to 1: autumn leaves on flat ground
		uint32_t StepCount = 0;          ///< Footsteps in Steps
		float SurfaceDust = 0.0f;        ///< 0 to 2: dust settled on upward faces in old ruins (interiors only)
		float SurfaceSoot = 0.0f;        ///< 0 to 2: soot blackening the walls and ceilings above Fires (interiors only)
		uint32_t FireCount = 0;          ///< Fires in Fires
		float4 Steps[8]{};  ///< Recent footsteps for puddle ripples: xyz absolute foot position, w Time the foot came down
		float4 Fires[8]{};  ///< Nearest fires (Heat Haze): xyz absolute centre, w radius
		float SurfaceMoss = 0.0f;    ///< 0 to 2: moss on damp, shaded rock and old stone (exteriors)
		float SurfaceLichen = 0.0f;  ///< 0 to 2: lichen crusts on exposed rock and old stone (exteriors)
		float PuddleIce = 0.0f;      ///< 0 to 1: standing water frozen over in the cold months
		float SnowDrift = 0.0f;      ///< 0 to 2: wind-blown spindrift on snow and leeward drifts (scaled by wind in the shader)
		float WaterMist = 0.0f;      ///< 0 to 2: mist over water on cold, calm dawns (drawn by Exponential Height Fog)
		uint32_t MistBoxCount = 0;   ///< Water planes in MistBoxes
		float2 NaturePad{};
		float4 MistBoxes[8]{};    ///< Nearest water planes: xy min corner, zw max corner (absolute)
		float4 MistHeights[2]{};  ///< Water surface height of each MistBoxes entry
	};
	STATIC_ASSERT_ALIGNAS_16(PerFrame);
	bool rainFlowLatched = false;
	bool rainFlowAtBoot = false;
	static_assert(sizeof(Settings) == 204);
	static_assert(offsetof(PerFrame, settings) == 80);
	static_assert(sizeof(PerFrame) == 768);

	struct DebugSettings
	{
		bool EnableWetnessOverride = false;
		bool EnablePuddleOverride = false;
		bool EnableRainOverride = false;
		bool EnableIntExOverride = false;
		float2 WetnessOverride = float2(0.0f, 0.0f);
		float2 PuddleWetnessOverride = float2(0.0f, 0.0f);
		float2 RainOverride = float2(0.0f, 0.0f);
	} debugSettings;

	Settings settings;

	/** @brief Surface weather strengths (CPU only, saved under "SurfaceWeather"): 0 turns each effect off. */
	struct SurfaceWeather
	{
		float Drying = 1.0f;      ///< Sunlit, open faces dry before sheltered ones once the rain stops.
		float Frost = 1.0f;       ///< Frost on clear cold nights, melting where the morning sun lands.
		float LeafLitter = 1.0f;  ///< Fallen leaves on the ground in autumn, under trees most.
		float Mud = 1.0f;         ///< Mud caked on actors' boots and legs (simulated by SnowDeformation, drawn by Skin).
		float Dust = 1.0f;        ///< Dust settled on floors and ledges in crypts and Dwemer ruins.
		float Soot = 1.0f;        ///< Soot above indoor fires (needs Heat Haze, which finds the fires).
		float Moss = 1.0f;        ///< Moss on the damp, shaded, north and top faces of rocks and old stone.
		float Lichen = 1.0f;      ///< Lichen crusts on exposed rocks and old stone, more of it up high.
		float PuddleIce = 1.0f;   ///< Puddles frozen over in the cold months.
		float SnowDrift = 1.0f;   ///< Spindrift snaking over snow in strong wind, and snow piled on leeward slopes.
		float WaterMist = 1.0f;   ///< Mist lying on lakes and rivers at cold, calm dawns (needs Exponential Height Fog volumetrics).
	} surfaceWeather;
	/** @brief Collects the nearest water planes for the dawn water mist. */
	void GatherMistBoxes(PerFrame& a_data) const;
	/** @brief Fills the interior surface amounts: dust in old ruins, soot above the nearest fires. */
	void UpdateInteriorSurfaces(PerFrame& a_data) const;
	mutable const RE::BGSLocation* dustLocation = nullptr;
	mutable bool dustyLocation = false;
	/** @brief Session-only: shows frost and leaf litter at full strength whatever the date and weather, to check them. */
	bool surfaceWeatherPreview = false;

	/** @brief Records a footstep so standing water under it rings out (called by ParticleSim for every footstep it resolves). */
	void RecordStep(const RE::NiPoint3& a_footPosition);
	static constexpr uint32_t kMaxSteps = 8;
	static constexpr uint32_t kMaxMistBoxes = 8;
	static constexpr float kStepRippleLife = 2.0f;  ///< Mirrors StepRippleLife in WetnessEffects.hlsli
	mutable std::mutex stepsLock;
	std::array<float4, kMaxSteps> steps{};
	uint32_t nextStep = 0;

	/** @brief Fills the surface weather amounts from the calendar, the weather and Seasons. */
	void UpdateSurfaceWeather(PerFrame& a_data) const;

	// Climate preset system
	enum class ClimatePreset : uint32_t
	{
		Custom = 0,
		Legacy = 1,
		NordicStandard = 2,
		ArcticTundra = 3,
		TemperateCoastal = 4,
		MonsoonExtreme = 5
	};
	struct ClimateSettings
	{
		float wetnessMultiplier;
		float puddleMultiplier;
		float transitionSpeed;
		float raindropChance;
		float raindropGridSize;
		float raindropInterval;
	};
	static constexpr ClimatePreset defaultPreset = ClimatePreset::NordicStandard;
	ClimatePreset climatePreset = defaultPreset;

	/** @brief Builds the per-frame constant buffer data including weather state and settings. */
	PerFrame GetCommonBufferData() const;

	mutable PerFrame lastPerFrame{};
	bool IsDry(RE::BSRenderPass* a_pass, uint32_t a_descriptor) const;

	/** @brief Advances the rain animation clock; runs once per frame, however often the feature buffer is rebuilt. */
	virtual void Reset() override;

	/** @brief Updates wetness state and binds the per-frame constant buffer. */
	virtual void Prepass() override;
	/** @brief Detects Splashes of Storms mod presence for compatibility handling. */
	virtual void PostPostLoad() override;
	/** @brief Registers the actor events that tag character rain surfaces. */
	virtual void DataLoaded() override;
	/** @brief Clears retained character wetness and queues the loaded actors for tagging. */
	virtual void GameLoaded() override;

	/** @brief Draws the ImGui settings panel for wetness effects configuration. */
	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;

	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;

	virtual void RestoreDefaultSettings() override;

	/** @brief Returns the weather analysis configuration for the debug weather analysis panel. */
	virtual WeatherAnalysisConfig GetWeatherAnalysisConfig() const override
	{
		return WeatherAnalysisConfig("Rain & Wetness Analysis", [this]() {
			this->DrawWeatherAnalysis();
		});
	}

	// Constants and utilities for rain intensity calculations
	static constexpr float MAX_RAIN_PARTICLE_DENSITY = 3.0f;

	/**
	 * @brief Extracts rain intensity from the active precipitation geometry and weather.
	 * @param precipObject The precipitation particle geometry.
	 * @param weather The current weather form.
	 * @return Normalized rain intensity in the range [0, 1].
	 */
	static float GetRainIntensity(RE::NiPointer<RE::BSGeometry> precipObject, RE::TESWeather* weather);
	/**
	 * @brief Calculates the precipitation rate in mm/hr from raindrop shader parameters.
	 * @param raindropChance Probability of a raindrop spawning per grid cell per interval.
	 * @param raindropGridSizeGameUnits Size of each raindrop grid cell in game units.
	 * @param raindropIntervalSeconds Time between raindrop spawn attempts in seconds.
	 * @param mlPerDrop Volume of each raindrop in milliliters.
	 * @return Estimated precipitation rate in mm/hr.
	 */
	float CalculatePrecipitationRate(float raindropChance, float raindropGridSizeGameUnits, float raindropIntervalSeconds, float mlPerDrop = 0.01f) const;
	/**
	 * @brief Returns the climate settings for a given preset.
	 * @param preset The climate preset to look up.
	 * @return Reference to the preset's climate settings.
	 */
	static const ClimateSettings& GetClimateSettings(ClimatePreset preset);
	/**
	 * @brief Applies a climate preset, overwriting the current wetness and raindrop settings.
	 * @param preset The climate preset to apply.
	 */
	void ApplyClimatePreset(ClimatePreset preset);
	/**
	 * @brief Checks whether the current settings exactly match a given climate preset.
	 * @param preset The climate preset to compare against.
	 * @return True if all settings match the preset values.
	 */
	bool DoesCurrentSettingsMatchPreset(ClimatePreset preset) const;
	/** @brief Detects which climate preset matches the current settings, if any. */
	void DetectCurrentPreset();
	/** @brief Returns whether render-pass geometry needs character rain surface classification. */
	bool ShouldClassifyCharacterRainSurfaces() const
	{
		return loaded && classifyCharacterRainSurfaces;
	}

private:
	void DrawWeatherAnalysis() const;

	/** @brief Draws the character rain spot and wetness settings. */
	void DrawCharacterRainSettings();

	/** @brief Restores character rain settings to their default values. */
	void RestoreCharacterRainDefaults();

	/** @brief Updates character rain parameters for the current frame. */
	void UpdateCharacterRainData(PerFrame& a_data) const;

	mutable float characterSurfaceWetness = 0.0f;
	mutable bool classifyCharacterRainSurfaces = false;
	mutable Util::FrameLatch characterWetnessFrame;

	size_t rainTimer = 0;  // microseconds; size_t for precision
	bool splashesOfStormsLoaded = false;

	// Weather wetness calculation result for debug display
	struct WeatherWetnessResult
	{
		float wetness = 0.0f;
		float puddleWetness = 0.0f;
	};

	WeatherWetnessResult CalculateWeatherWetness(RE::TESWeather* weather, float weatherPct, bool isCurrentWeather) const;
};

#pragma warning(pop)
