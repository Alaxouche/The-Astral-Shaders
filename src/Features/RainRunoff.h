#pragma once

#include "Buffer.h"

/**
 * @brief Rain Runoff: rain soaks into the ground, and what the ground cannot take runs down its slopes and gathers
 * in its hollows.
 *
 * A shallow-water simulation (virtual pipes) runs on the GPU over a 512 x 512 grid of 32-unit texels centred
 * on the player, about four cells across. The ground under it is Ice Cover's land map (Snow Cover), which holds
 * the terrain heights of the loaded cells and the placed water that swallows the runoff. Each texel also holds
 * a soil moisture: dry soil drinks the rain, so a shower only wets the ground, and runoff starts once the soil
 * is saturated or the rain is heavier than the soil can take (Horton). How hard it rains comes from the weather:
 * rain and storm intensities are settings, a weather counts as a storm by its thunder, wind or drop density.
 * Rain falls where the sky reaches the ground (Skylighting), and dry weather evaporates the water and dries the
 * soil. The grid wraps around the world, so following the player only clears the strips that come into view;
 * those start with the soil moisture the weather has given open ground, tracked on the CPU in game time.
 *
 * The Lighting shader reads the result on the landscape (RainRunoff.hlsli at PS t115) and hands it to Wetness
 * Effects as standing water on gentle ground, a wet running film on slopes, and flow ripples.
 */
struct RainRunoff : Feature
{
	virtual inline std::string GetName() override { return "Rain Runoff"; }
	virtual std::string GetDisplayName() override { return T("feature.rain_runoff.name", "Rain Runoff"); }
	virtual inline std::string GetShortName() override { return "RainRunoff"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kSkyAndWeather; }
	virtual inline std::string_view GetShaderDefineName() override { return "RAIN_RUNOFF"; }
	virtual inline bool HasShaderDefine(RE::BSShader::Type a_type) override { return a_type == RE::BSShader::Type::Lighting; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.rain_runoff.description", "Rain soaks into the ground first. Once the soil is full, or in a downpour, the water runs down the slopes and gathers in the real hollows of the terrain, then dries up once the weather clears."),
			{ T("feature.rain_runoff.key_feature_1", "Water simulation on the GPU over the ground around the player"),
				T("feature.rain_runoff.key_feature_2", "Light rain only wets the ground, storms fill the hollows"),
				T("feature.rain_runoff.key_feature_3", "Soil that fills up with water and dries out again"),
				T("feature.rain_runoff.key_feature_4", "Puddles only on gentle ground, a wet running film on slopes"),
				T("feature.rain_runoff.key_feature_5", "Roofs and dense trees keep the rain off the ground under them"),
				T("feature.rain_runoff.key_feature_6", "Needs Snow Cover (terrain map) and Wetness Effects") } };
	}

	/** @brief Cells per side of the simulated grid; mirrors RainRunoff::GridSize in Common.hlsli. */
	static constexpr uint32_t kGridSize = 512;
	/** @brief Game units per texel; mirrors RainRunoff::TexelSize in Common.hlsli. */
	static constexpr float kTexelSize = 32.0f;
	/** @brief Lighting PS slot of the surface texture; compute-only everywhere else. */
	static constexpr UINT kSurfaceSlot = 115;
	/** @brief Millimetres per game unit (a unit is 1/70 of a metre). */
	static constexpr float kMillimetresPerUnit = 1000.0f / 70.0f;

	/** @brief Persisted user settings. Rates are in millimetres per game hour, so they follow the timescale. */
	struct Settings
	{
		bool Enabled = true;
		/** @brief Rain falling in an ordinary rain weather. */
		float RainIntensity = 4.0f;
		/** @brief Rain falling in a storm (thunder, strong wind or dense drops). */
		float StormIntensity = 14.0f;
		/** @brief Rain dry soil absorbs. */
		float InfiltrationDry = 3.0f;
		/** @brief Rain saturated soil still drains away. */
		float InfiltrationWet = 1.0f;
		/** @brief Water the soil holds before it is saturated, in millimetres. */
		float SoilCapacity = 8.0f;
		/** @brief Water the soil loses in dry weather. */
		float SoilDrying = 1.5f;
		/** @brief Standing water lost in dry weather. */
		float Evaporation = 2.0f;
		/** @brief Deepest the water gets, in game units; more overflows away. */
		float MaxWaterDepth = 3.0f;
		/** @brief Fastest the water runs, in game units per real second. */
		float FlowSpeed = 60.0f;
		/** @brief Steepest ground water stands on, rise over run. */
		float PuddleSlope = 0.12f;
		/** @brief Depth at which standing water starts to show, and at which it covers the ground, in game units. */
		float PuddleStart = 0.25f;
		float PuddleFull = 1.2f;
		/** @brief How dark and glossy the ground gets where water runs, ran or soaked in. */
		float Wetness = 0.6f;
		/** @brief Strength of the ripples on running water. */
		float Ripples = 0.7f;
		/** @brief Scales simulated time: higher fills and dries faster. */
		float SimulationSpeed = 1.0f;
	};

	/** @brief Per-frame shader data; mirrors RainRunoffSettings in SharedData.hlsli. */
	struct GPUSettings
	{
		int32_t Origin[2]{};
		uint32_t Enabled = 0;
		float DepthStart = 0.0f;
		float DepthFull = 1.0f;
		float DampStrength = 0.0f;
		float FlowStrength = 0.0f;
		float Fade = 1.0f;  ///< Eases the water and wetness out over the seconds before the simulation sleeps
	};
	static_assert(sizeof(GPUSettings) == 32);

	Settings settings;

	/** @brief Window origin and display settings for this frame, or Enabled = 0 when nothing is simulated. */
	GPUSettings GetCommonBufferData();

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void Prepass() override;
	virtual void GameLoaded() override;
	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

private:
	/** @brief Mirrors cbuffer RunoffParams in RainRunoffCS.hlsl. */
	struct alignas(16) Params
	{
		int32_t Origin[2]{};
		int32_t PreviousOrigin[2]{};
		float CameraPosition[3]{};
		float DeltaTime = 0.0f;
		float RainRate = 0.0f;
		float InfiltrationDry = 0.0f;
		float InfiltrationWet = 0.0f;
		float SoilCapacity = 0.0f;
		float SoilDryRate = 0.0f;
		float Evaporation = 0.0f;
		float Raining = 0.0f;
		float InitialSoil = 0.0f;
		float MaxDepth = 0.0f;
		float SpeedLimit = 0.0f;
		float Gravity = 0.0f;
		float Friction = 0.0f;
		uint32_t Clear = 0;
		float DampDryRate = 0.0f;
		float MaxPuddleSlope = 0.0f;
		float pad = 0.0f;
	};
	static_assert(sizeof(Params) == 96);

	/** @brief Rain falling now, from the current and the fading weather. */
	struct Weather
	{
		float millimetresPerHour = 0.0f;  // on open ground
		float raining = 0.0f;             // 0 to 1, how much of the sky is a rain weather
		float storm = 0.0f;               // 0 ordinary rain to 1 storm, of the dominant rain weather
	};

	/** @brief Rain in millimetres per game hour a weather brings at full strength, and how stormy it is. */
	float GetWeatherRain(const RE::TESWeather* a_weather, float& o_storm) const;
	/** @brief Rain falling now; nothing indoors or while the sky is not drawn. */
	Weather GetWeather() const;
	/** @brief Steps the open-ground soil moisture over a_hours of the current weather. */
	void IntegrateSoil(float a_hours, const Weather& a_weather);

	void CreateResources();
	ID3D11ComputeShader* GetShader(uint32_t a_pass);
	/** @brief Decides whether the grid runs this frame and where its window lies. */
	void UpdateWindow();
	void Simulate(float a_deltaTime);

	eastl::unique_ptr<Texture2D> terrain;
	eastl::unique_ptr<Texture2D> water;
	eastl::unique_ptr<Texture2D> damp;
	eastl::unique_ptr<Texture2D> soil;
	eastl::unique_ptr<Texture2D> surface;
	eastl::unique_ptr<StructuredBuffer> flux;
	eastl::unique_ptr<ConstantBuffer> params;

	std::array<winrt::com_ptr<ID3D11ComputeShader>, 3> shaders;
	std::array<bool, 3> shaderFailed{};
	bool shadersSkylighting = false;

	GPUSettings gpuSettings{};
	int32_t previousOrigin[2]{};
	bool needsClear = true;
	bool active = false;
	bool ranThisFrame = false;
	float lastGameHours = -1.0f;
	Weather weather{};
	/** @brief Soil moisture 0 to 1 of open ground under the weather so far; negative until the first rain check. */
	float soilEstimate = -1.0f;
	RE::TESWorldSpace* lastWorldSpace = nullptr;
	uint32_t lastFrame = UINT32_MAX;
	uint32_t stepsThisFrame = 0;
	/** @brief Why the grid is not running, shown in the Debug section. */
	enum class Idle
	{
		None,
		Off,
		NoSnowCover,
		NoWetness,
		NotOutside,
		NoTerrain,
		NoResources,
		ShaderFailed,
		Dry,  ///< dry weather and no water left: the simulation sleeps
	};
	Idle idle = Idle::Off;
	/** @brief Game hours of standing water the grid may still hold after the rain stopped; 0 lets it sleep. */
	float wetHoursLeft = 0.0f;
	/** Dry weather: 1 while the grid shows, falls to 0 before the simulation sleeps so nothing pops out. */
	float sleepFade = 1.0f;
	/** @brief Game hours the deepest water and the damp take to go in dry weather. */
	float GetSettleHours() const;
};
