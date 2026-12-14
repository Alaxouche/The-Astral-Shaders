#include "RainRunoff.h"

#include "Features/Skylighting.h"
#include "Features/SnowCover.h"
#include "Features/WetnessEffects.h"
#include "Globals.h"
#include "Menu.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/DebugSection.h"
#include "Utils/Game.h"
#include "Utils/UI.h"

#define I18N_KEY_PREFIX "feature.rain_runoff."

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
	RainRunoff::Settings,
	Enabled,
	RainIntensity,
	StormIntensity,
	InfiltrationDry,
	InfiltrationWet,
	SoilCapacity,
	SoilDrying,
	Evaporation,
	MaxWaterDepth,
	FlowSpeed,
	PuddleSlope,
	PuddleStart,
	PuddleFull,
	Wetness,
	Ripples,
	SimulationSpeed)

namespace
{
	// Fixed substep the simulation is tuned for, and the most substeps one frame may take.
	constexpr float kStep = 1.0f / 60.0f;
	constexpr uint32_t kMaxSteps = 4;
	// Longer substeps than this are cut short: the pipe model stays stable while Gravity * dt^2 stays small.
	constexpr float kMaxStep = 1.0f / 30.0f;
	// Flux gained per second per unit of head difference, and share of the flux lost per second.
	constexpr float kGravity = 30.0f;
	constexpr float kFriction = 3.0f;
	// Wetness lost per second in dry weather once the water is gone (about two minutes to dry).
	constexpr float kDampDryRate = 1.0f / 120.0f;
	// A frame that moves the calendar on by more than this (waiting, sleeping, fast travel) restarts the water;
	// the soil keeps what the weather gave it over the skipped hours.
	constexpr float kTimeSkipHours = 0.25f;
	// Dry-weather sleep: game hours added for the damp fade after the water is gone, and the longest wait
	constexpr float kDampSettleHours = 1.0f;
	constexpr float kMaxSettleHours = 24.0f;
	// Real seconds over which the water, wetness and swept leaves ease out once the settle time has run out
	constexpr float kSleepFadeSeconds = 40.0f;
	// Longest soil step on the CPU, in game hours, so a long skip integrates in several steps.
	constexpr float kSoilStepHours = 0.25f;
	constexpr uint32_t kMaxSoilSteps = 96;
	// Precipitation particle density of a light rain and of the heaviest one (Wetness Effects' 1 to 3 scale).
	constexpr float kLightDensity = 1.0f;
	constexpr float kHeavyDensity = 3.0f;
	// Weather wind speed (0 to 1) from which rain counts as stormy, and at which it is a full storm.
	constexpr float kStormWindStart = 0.5f;
	constexpr float kStormWindFull = 0.85f;
	constexpr uint32_t kGroupSize = 8;

	constexpr const char* kPassDefines[3] = { "0", "1", "2" };

	float LinearStep(float a_edge0, float a_edge1, float a_value)
	{
		return a_edge1 > a_edge0 ? std::clamp((a_value - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f) : (a_value >= a_edge1 ? 1.0f : 0.0f);
	}

	float GetTimescale()
	{
		auto* calendar = globals::game::calendar;
		const float timescale = calendar && calendar->timeScale ? calendar->timeScale->value : 20.0f;
		return std::isfinite(timescale) ? std::clamp(timescale, 1.0f, 200.0f) : 20.0f;
	}
}

RainRunoff::GPUSettings RainRunoff::GetCommonBufferData()
{
	const uint32_t frame = globals::state->frameCount;
	if (frame != lastFrame) {
		lastFrame = frame;
		UpdateWindow();
	}
	return gpuSettings;
}

void RainRunoff::UpdateWindow()
{
	const bool wasActive = active;
	active = false;
	gpuSettings.Enabled = 0;

	auto stop = [&](Idle a_reason) {
		idle = a_reason;
		needsClear = true;
	};

	if (!loaded || !settings.Enabled) {
		stop(Idle::Off);
		return;
	}
	if (!globals::features::snowCover.loaded) {
		stop(Idle::NoSnowCover);
		return;
	}
	if (!globals::features::wetnessEffects.loaded) {
		stop(Idle::NoWetness);
		return;
	}
	auto* player = globals::game::player;
	if (globals::state->isLoadingMenuOpen || !player || Util::IsInterior()) {
		stop(Idle::NotOutside);
		return;
	}
	if (globals::features::snowCover.ice.GetCommonBufferData().LandSize == 0) {
		stop(Idle::NoTerrain);
		return;
	}

	auto* worldSpace = player->GetWorldspace();
	if (worldSpace != lastWorldSpace) {
		lastWorldSpace = worldSpace;
		needsClear = true;
	}
	weather = GetWeather();
	if (soilEstimate < 0.0f)
		soilEstimate = weather.raining > 0.0f ? 0.5f : 0.0f;
	float elapsedHours = 0.0f;
	if (auto* calendar = globals::game::calendar) {
		const float hours = calendar->GetHoursPassed();
		if (lastGameHours >= 0.0f) {
			const float elapsed = hours - lastGameHours;
			if (std::abs(elapsed) > kTimeSkipHours)
				needsClear = true;
			if (elapsed > 0.0f) {
				IntegrateSoil(elapsed, weather);
				elapsedHours = elapsed;
			}
		}
		lastGameHours = hours;
	}
	if (!wasActive)
		needsClear = true;

	// Dry weather: once the last puddle can have soaked in or evaporated, the grid holds nothing to show, so
	// the simulation sleeps and the shaders ignore it until rain returns (which restarts it from a dry grid).
	// A restart in dry weather starts it asleep, since a cleared grid is dry.
	if (weather.raining > 0.0f)
		wetHoursLeft = GetSettleHours();
	else if (needsClear)
		wetHoursLeft = 0.0f;
	else
		wetHoursLeft = std::max(wetHoursLeft - elapsedHours, 0.0f);
	// The settle time is an estimate: whatever the grid still shows then eases out instead of vanishing
	const bool paused = globals::game::ui && globals::game::ui->GameIsPaused();
	const float frameTime = paused || !globals::game::deltaTime ? 0.0f : std::clamp(*globals::game::deltaTime, 0.0f, 0.1f);
	if (!wasActive)
		sleepFade = 1.0f;
	if (weather.raining <= 0.0f && wetHoursLeft <= 0.0f) {
		sleepFade = std::max(sleepFade - frameTime / kSleepFadeSeconds, 0.0f);
		if (sleepFade <= 0.0f) {
			stop(Idle::Dry);
			return;
		}
	} else {
		// rain back during the fade: ease the grid back in rather than snapping it
		sleepFade = std::min(sleepFade + frameTime / 5.0f, 1.0f);
	}
	gpuSettings.Fade = sleepFade;

	const auto position = player->GetPosition();
	gpuSettings.Origin[0] = static_cast<int32_t>(std::floor(position.x / kTexelSize)) - static_cast<int32_t>(kGridSize / 2);
	gpuSettings.Origin[1] = static_cast<int32_t>(std::floor(position.y / kTexelSize)) - static_cast<int32_t>(kGridSize / 2);
	gpuSettings.DepthStart = settings.PuddleStart;
	gpuSettings.DepthFull = std::max(settings.PuddleFull, settings.PuddleStart + 0.01f);
	gpuSettings.DampStrength = settings.Wetness;
	gpuSettings.FlowStrength = settings.Ripples;

	if (!terrain || !surface || !soil) {
		stop(Idle::NoResources);
		return;
	}
	for (uint32_t pass = 0; pass < shaders.size(); ++pass) {
		if (shaderFailed[pass]) {
			stop(Idle::ShaderFailed);
			return;
		}
	}

	idle = Idle::None;
	gpuSettings.Enabled = 1;
	active = true;
}

float RainRunoff::GetSettleHours() const
{
	// the deepest water the grid holds, drained by evaporation and the wet-soil infiltration, plus the damp fade
	const float drain = std::max(settings.Evaporation + settings.InfiltrationWet, 0.1f);
	return std::clamp(std::max(settings.MaxWaterDepth, 0.0f) * kMillimetresPerUnit / drain + kDampSettleHours, kDampSettleHours, kMaxSettleHours);
}

float RainRunoff::GetWeatherRain(const RE::TESWeather* a_weather, float& o_storm) const
{
	o_storm = 0.0f;
	if (!a_weather || !a_weather->precipitationData || !a_weather->data.flags.any(RE::TESWeather::WeatherDataFlag::kRainy))
		return 0.0f;

	const float density = a_weather->precipitationData->GetSettingValue(RE::BGSShaderParticleGeometryData::DataID::kParticleDensity).f;
	// 0 and 255 both read as "no thunder" in the Creation Kit; anything else lightens the sky now and then
	const auto thunder = static_cast<uint8_t>(a_weather->data.thunderLightningFrequency);
	const float thundery = (thunder > 0 && thunder < 255) ? 1.0f : 0.0f;
	const float wind = a_weather->data.windSpeed / 255.0f;
	const float heavy = LinearStep(kLightDensity, kHeavyDensity, std::isfinite(density) ? density : 0.0f);
	o_storm = std::max({ thundery, heavy, LinearStep(kStormWindStart, kStormWindFull, wind) });
	return std::lerp(settings.RainIntensity, settings.StormIntensity, o_storm);
}

RainRunoff::Weather RainRunoff::GetWeather() const
{
	Weather result{};
	auto* sky = globals::game::sky;
	if (!sky || sky->mode.get() != RE::Sky::Mode::kFull || Util::IsInterior())
		return result;

	// the same fades the game uses for its rain particles (Sky::IsRaining), as Wetness Effects does
	const float progress = sky->currentWeatherPct;
	float currentStorm = 0.0f;
	float lastStorm = 0.0f;
	const float currentRain = GetWeatherRain(sky->currentWeather, currentStorm);
	const float lastRain = GetWeatherRain(sky->lastWeather, lastStorm);
	const float currentWeight = currentRain > 0.0f ? LinearStep(sky->currentWeather->data.precipitationBeginFadeIn / 255.0f, 1.0f, progress) : 0.0f;
	const float lastWeight = lastRain > 0.0f ? 1.0f - LinearStep(0.0f, sky->lastWeather->data.precipitationEndFadeOut / 255.0f, progress) : 0.0f;

	result.millimetresPerHour = currentRain * currentWeight + lastRain * lastWeight;
	result.raining = std::clamp(currentWeight + lastWeight, 0.0f, 1.0f);
	result.storm = currentWeight >= lastWeight ? currentStorm : lastStorm;
	return result;
}

void RainRunoff::IntegrateSoil(float a_hours, const Weather& a_weather)
{
	// the open-ground column of the GPU simulation, without the water that runs in from uphill
	const float capacity = std::max(settings.SoilCapacity, 0.1f);
	const uint32_t steps = std::clamp(static_cast<uint32_t>(std::ceil(a_hours / kSoilStepHours)), 1u, kMaxSoilSteps);
	const float step = a_hours / static_cast<float>(steps);
	for (uint32_t i = 0; i < steps; ++i) {
		const float dryness = 1.0f - soilEstimate;
		const float infiltration = settings.InfiltrationWet + (std::max(settings.InfiltrationDry, settings.InfiltrationWet) - settings.InfiltrationWet) * dryness * dryness;
		const float absorbed = std::min(a_weather.millimetresPerHour, infiltration);
		const float lost = settings.InfiltrationWet * soilEstimate + settings.SoilDrying * (1.0f - a_weather.raining);
		soilEstimate = std::clamp(soilEstimate + (absorbed - lost) * step / capacity, 0.0f, 1.0f);
	}
}

void RainRunoff::SetupResources()
{
	// A failed D3D call throws, and nothing above a feature's SetupResources catches it: disable instead of crashing.
	try {
		CreateResources();
	} catch (const std::exception& e) {
		logger::error("[Rain Runoff] Could not create GPU resources ({}); the feature is disabled", e.what());
		failedLoadedMessage = "Disabled: GPU resources could not be created";
		loaded = false;
		terrain = nullptr;
		water = nullptr;
		damp = nullptr;
		soil = nullptr;
		surface = nullptr;
		flux = nullptr;
		params = nullptr;
	}
}

void RainRunoff::CreateResources()
{
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = kGridSize;
	desc.Height = kGridSize;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

	auto create = [&](DXGI_FORMAT a_format, const char* a_name) {
		desc.Format = a_format;
		auto texture = eastl::make_unique<Texture2D>(desc, a_name);
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = a_format;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Texture2D.MipLevels = 1;
		texture->CreateSRV(srvDesc);
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = a_format;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		texture->CreateUAV(uavDesc);
		return texture;
	};

	terrain = create(DXGI_FORMAT_R32G32B32A32_FLOAT, "RainRunoff::Terrain");
	water = create(DXGI_FORMAT_R32_FLOAT, "RainRunoff::Water");
	damp = create(DXGI_FORMAT_R32_FLOAT, "RainRunoff::Damp");
	soil = create(DXGI_FORMAT_R32_FLOAT, "RainRunoff::Soil");
	surface = create(DXGI_FORMAT_R16G16B16A16_FLOAT, "RainRunoff::Surface");

	constexpr uint64_t cells = static_cast<uint64_t>(kGridSize) * kGridSize;
	flux = eastl::make_unique<StructuredBuffer>(StructuredBufferDesc<float4>(cells, true, false), static_cast<UINT>(cells), "RainRunoff::Flux");
	flux->CreateSRV();
	flux->CreateUAV();

	params = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<Params>(), "RainRunoff::Params");
	needsClear = true;
}

void RainRunoff::ClearShaderCache()
{
	for (auto& shader : shaders)
		shader = nullptr;
	shaderFailed = {};
}

ID3D11ComputeShader* RainRunoff::GetShader(uint32_t a_pass)
{
	const bool skylighting = globals::features::skylighting.loaded;
	if (a_pass == 0 && shaders[0] && skylighting != shadersSkylighting)
		shaders[0] = nullptr;
	if (!shaders[a_pass] && !shaderFailed[a_pass]) {
		std::vector<std::pair<const char*, const char*>> defines{ { "PASS", kPassDefines[a_pass] } };
		if (a_pass == 0 && skylighting)
			defines.push_back({ "SKYLIGHTING", nullptr });
		shaders[a_pass].attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\RainRunoff\\RainRunoffCS.hlsl", defines, "cs_5_0")));
		if (!shaders[a_pass]) {
			shaderFailed[a_pass] = true;
			logger::warn("[Rain Runoff] Simulation pass {} failed to compile; the feature is off until the shader cache is cleared", a_pass);
		}
		if (a_pass == 0)
			shadersSkylighting = skylighting;
	}
	return shaders[a_pass].get();
}

void RainRunoff::GameLoaded()
{
	needsClear = true;
	lastGameHours = -1.0f;
	soilEstimate = -1.0f;
}

void RainRunoff::Prepass()
{
	ranThisFrame = false;
	stepsThisFrame = 0;
	if (!active)
		return;

	const float frameTime = globals::game::deltaTime ? std::clamp(*globals::game::deltaTime, 0.0f, 0.1f) : 0.0f;
	Simulate(frameTime * std::clamp(settings.SimulationSpeed, 0.0f, 10.0f));
	if (!ranThisFrame)
		return;

	auto* view = surface->srv.get();
	globals::d3d::context->PSSetShaderResources(kSurfaceSlot, 1, &view);
}

void RainRunoff::Simulate(float a_deltaTime)
{
	ID3D11ComputeShader* passes[3] = { GetShader(0), GetShader(1), GetShader(2) };
	if (!passes[0] || !passes[1] || !passes[2])
		return;

	auto* land = globals::features::snowCover.ice.GetLandView();
	auto* landVertices = globals::features::snowCover.ice.GetLandVertexView();
	auto* state = globals::state;
	if (!land || !landVertices || !state->sharedDataCB || !state->featureDataCB)
		return;

	auto& skylighting = globals::features::skylighting;
	ID3D11ShaderResourceView* probes = shadersSkylighting && skylighting.texProbeArray ? skylighting.texProbeArray->srv.get() : nullptr;

	uint32_t steps = std::clamp(static_cast<uint32_t>(std::ceil(a_deltaTime / kStep)), 1u, kMaxSteps);
	const float stepTime = std::min(a_deltaTime / static_cast<float>(steps), kMaxStep);

	// millimetres per game hour to game units per real second
	const float perSecond = GetTimescale() / (3600.0f * kMillimetresPerUnit);

	Params data{};
	data.Origin[0] = gpuSettings.Origin[0];
	data.Origin[1] = gpuSettings.Origin[1];
	data.PreviousOrigin[0] = needsClear ? gpuSettings.Origin[0] : previousOrigin[0];
	data.PreviousOrigin[1] = needsClear ? gpuSettings.Origin[1] : previousOrigin[1];
	const auto eye = Util::GetEyePosition();
	data.CameraPosition[0] = eye.x;
	data.CameraPosition[1] = eye.y;
	data.CameraPosition[2] = eye.z;
	data.DeltaTime = stepTime;
	data.RainRate = weather.millimetresPerHour * perSecond;
	data.InfiltrationDry = std::max(settings.InfiltrationDry, settings.InfiltrationWet) * perSecond;
	data.InfiltrationWet = settings.InfiltrationWet * perSecond;
	data.SoilCapacity = std::max(settings.SoilCapacity, 0.1f) / kMillimetresPerUnit;
	data.SoilDryRate = settings.SoilDrying * perSecond;
	data.Evaporation = settings.Evaporation * perSecond;
	data.Raining = weather.raining;
	data.InitialSoil = std::clamp(soilEstimate, 0.0f, 1.0f);
	data.MaxDepth = settings.MaxWaterDepth;
	data.SpeedLimit = settings.FlowSpeed;
	data.Gravity = kGravity;
	data.Friction = kFriction;
	data.Clear = needsClear ? 1u : 0u;
	data.DampDryRate = kDampDryRate;
	data.MaxPuddleSlope = std::max(settings.PuddleSlope, 0.01f);

	auto* context = globals::d3d::context;
	auto* cb = params->CB();
	ID3D11Buffer* shared[] = { state->sharedDataCB->CB(), state->featureDataCB->CB() };
	ID3D11ShaderResourceView* nullViews[4]{};
	ID3D11UnorderedAccessView* nullUavs[5]{};
	constexpr UINT groups = kGridSize / kGroupSize;

	globals::profiler->BeginPass("RainRunoff::Simulate");
	context->CSSetConstantBuffers(5, 2, shared);

	params->Update(data);
	context->CSSetConstantBuffers(0, 1, &cb);
	context->CSSetShaderResources(IceCover::LAND_SLOT, 1, &land);
	context->CSSetShaderResources(IceCover::LAND_VERTEX_SLOT, 1, &landVertices);
	context->CSSetShaderResources(2, 1, &probes);
	{
		ID3D11UnorderedAccessView* uavs[5] = { terrain->uav.get(), water->uav.get(), flux->UAV(), damp->uav.get(), soil->uav.get() };
		context->CSSetUnorderedAccessViews(0, 5, uavs, nullptr);
		context->CSSetShader(passes[0], nullptr, 0);
		context->Dispatch(groups, groups, 1);
		context->CSSetUnorderedAccessViews(0, 5, nullUavs, nullptr);
	}
	context->CSSetShaderResources(IceCover::LAND_SLOT, 1, nullViews);
	context->CSSetShaderResources(IceCover::LAND_VERTEX_SLOT, 1, nullViews);
	context->CSSetShaderResources(2, 1, nullViews);

	data.Clear = 0;
	for (uint32_t step = 0; step < steps; ++step) {
		if (step > 0) {
			params->Update(data);
		}
		{
			ID3D11ShaderResourceView* views[2] = { terrain->srv.get(), water->srv.get() };
			context->CSSetShaderResources(0, 2, views);
			ID3D11UnorderedAccessView* uav = flux->UAV();
			context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
			context->CSSetShader(passes[1], nullptr, 0);
			context->Dispatch(groups, groups, 1);
			context->CSSetUnorderedAccessViews(0, 1, nullUavs, nullptr);
			context->CSSetShaderResources(0, 2, nullViews);
		}
		{
			auto* terrainView = terrain->srv.get();
			auto* fluxView = flux->SRV();
			context->CSSetShaderResources(0, 1, &terrainView);
			context->CSSetShaderResources(3, 1, &fluxView);
			ID3D11UnorderedAccessView* uavs[4] = { water->uav.get(), damp->uav.get(), surface->uav.get(), soil->uav.get() };
			context->CSSetUnorderedAccessViews(0, 4, uavs, nullptr);
			context->CSSetShader(passes[2], nullptr, 0);
			context->Dispatch(groups, groups, 1);
			context->CSSetUnorderedAccessViews(0, 4, nullUavs, nullptr);
			context->CSSetShaderResources(0, 4, nullViews);
		}
	}

	ID3D11Buffer* nullBuffer = nullptr;
	context->CSSetConstantBuffers(0, 1, &nullBuffer);
	context->CSSetShader(nullptr, nullptr, 0);
	globals::profiler->EndPass();

	previousOrigin[0] = gpuSettings.Origin[0];
	previousOrigin[1] = gpuSettings.Origin[1];
	needsClear = false;
	stepsThisFrame = steps;
	ranThisFrame = true;
}

void RainRunoff::DrawSettings()
{
	ImGui::Checkbox(T(TKEY("enabled"), "Enabled"), &settings.Enabled);
	const auto& warning = Menu::GetSingleton()->GetTheme().StatusPalette.Warning;
	if (!globals::features::snowCover.loaded)
		ImGui::TextColored(warning, "%s", T(TKEY("needs_snow_cover"), "Needs Snow Cover: its terrain map is the ground the water runs on."));
	if (!globals::features::wetnessEffects.loaded)
		ImGui::TextColored(warning, "%s", T(TKEY("needs_wetness"), "Needs Wetness Effects: it draws the water."));

	const auto slider = [](const char* a_label, float* a_value, float a_min, float a_max, const char* a_format, const char* a_tooltip) {
		ImGui::SliderFloat(a_label, a_value, a_min, a_max, a_format, ImGuiSliderFlags_AlwaysClamp);
		if (auto _tt = Util::HoverTooltipWrapper())
			ImGui::TextWrapped("%s", a_tooltip);
	};

	ImGui::SeparatorText(T(TKEY("weather"), "Weather"));
	slider(T(TKEY("rain_intensity"), "Rain"), &settings.RainIntensity, 0.0f, 30.0f, "%.1f mm/h",
		T(TKEY("rain_intensity_tooltip"), "Millimetres of rain per game hour in an ordinary rain weather. Real rain is 1 to 8."));
	slider(T(TKEY("storm_intensity"), "Storm"), &settings.StormIntensity, 0.0f, 60.0f, "%.1f mm/h",
		T(TKEY("storm_intensity_tooltip"), "Millimetres of rain per game hour in a storm: a rain weather with thunder, strong wind or dense drops. Real downpours are 10 to 50."));

	ImGui::SeparatorText(T(TKEY("ground"), "Ground"));
	slider(T(TKEY("infiltration_dry"), "Dry Soil Absorption"), &settings.InfiltrationDry, 0.0f, 40.0f, "%.1f mm/h",
		T(TKEY("infiltration_dry_tooltip"), "Rain dry soil drinks per game hour. Rain lighter than this never runs off until the soil fills up."));
	slider(T(TKEY("infiltration_wet"), "Saturated Soil Drainage"), &settings.InfiltrationWet, 0.0f, 20.0f, "%.1f mm/h",
		T(TKEY("infiltration_wet_tooltip"), "Rain a saturated soil still drains away per game hour. Everything above it runs off."));
	slider(T(TKEY("soil_capacity"), "Soil Capacity"), &settings.SoilCapacity, 1.0f, 60.0f, "%.0f mm",
		T(TKEY("soil_capacity_tooltip"), "Water the soil holds before it is saturated. Higher takes longer rain before water starts to run."));
	slider(T(TKEY("soil_drying"), "Soil Drying"), &settings.SoilDrying, 0.0f, 10.0f, "%.1f mm/h",
		T(TKEY("soil_drying_tooltip"), "Water the soil loses per game hour once the rain stops."));
	slider(T(TKEY("evaporation"), "Evaporation"), &settings.Evaporation, 0.0f, 20.0f, "%.1f mm/h",
		T(TKEY("evaporation_tooltip"), "Standing water lost per game hour once the rain stops, on top of what the soil drinks."));

	ImGui::SeparatorText(T(TKEY("water"), "Water"));
	slider(T(TKEY("max_depth"), "Max Depth"), &settings.MaxWaterDepth, 0.5f, 16.0f, "%.1f",
		T(TKEY("max_depth_tooltip"), "Deepest a puddle gets, in game units; more overflows away."));
	slider(T(TKEY("flow_speed"), "Flow Speed"), &settings.FlowSpeed, 10.0f, 300.0f, "%.0f",
		T(TKEY("flow_speed_tooltip"), "Fastest the water runs downhill, in game units per second. Thin films run slower."));
	slider(T(TKEY("puddle_slope"), "Puddle Max Slope"), &settings.PuddleSlope, 0.02f, 0.5f, "%.2f",
		T(TKEY("puddle_slope_tooltip"), "Steepest ground (rise over run) where water shows as a puddle. Steeper ground only shows a wet running film."));

	ImGui::SeparatorText(T(TKEY("look"), "Look"));
	slider(T(TKEY("puddle_start"), "Puddle Threshold"), &settings.PuddleStart, 0.0f, 2.0f, "%.2f",
		T(TKEY("puddle_start_tooltip"), "Water depth where standing water starts to show. Lower shows thin sheets of water too."));
	slider(T(TKEY("puddle_full"), "Puddle Full Depth"), &settings.PuddleFull, 0.1f, 8.0f, "%.2f",
		T(TKEY("puddle_full_tooltip"), "Water depth at which a puddle fully covers the ground texture."));
	slider(T(TKEY("wetness"), "Wet Ground"), &settings.Wetness, 0.0f, 1.0f, "%.2f",
		T(TKEY("wetness_tooltip"), "How dark and glossy the ground gets where water runs, ran or soaked in."));
	slider(T(TKEY("ripples"), "Flow Ripples"), &settings.Ripples, 0.0f, 2.0f, "%.2f",
		T(TKEY("ripples_tooltip"), "Ripples carried along by water running down slopes."));
	slider(T(TKEY("simulation_speed"), "Simulation Speed"), &settings.SimulationSpeed, 0.25f, 10.0f, "%.2f",
		T(TKEY("simulation_speed_tooltip"), "Speeds up simulated time: puddles fill, run and dry faster."));
}

void RainRunoff::DrawDebugSection()
{
	Util::DebugSection section;
	if (!section)
		return;

	switch (idle) {
	case Idle::None:
		ImGui::TextUnformatted(T(TKEY("debug_running"), "Simulating"));
		ImGui::Text(T(TKEY("debug_window"), "Window origin (texels): %d, %d"), gpuSettings.Origin[0], gpuSettings.Origin[1]);
		ImGui::Text(T(TKEY("debug_steps"), "Substeps this frame: %u"), stepsThisFrame);
		ImGui::Text(T(TKEY("debug_rain"), "Rain: %.1f mm/h (rain weather %.0f%%, storm %.0f%%)"), weather.millimetresPerHour, weather.raining * 100.0f, weather.storm * 100.0f);
		ImGui::Text(T(TKEY("debug_soil"), "Open-ground soil moisture: %.0f%%"), std::max(soilEstimate, 0.0f) * 100.0f);
		if (weather.raining <= 0.0f)
			ImGui::Text(T(TKEY("debug_settle"), "Sleeps in %.1f game hours unless rain returns"), wetHoursLeft);
		break;
	case Idle::Off:
		ImGui::TextUnformatted(T(TKEY("debug_off"), "Off"));
		break;
	case Idle::NoSnowCover:
		ImGui::TextWrapped("%s", T(TKEY("debug_no_snow_cover"), "Idle: Snow Cover is not loaded."));
		break;
	case Idle::NoWetness:
		ImGui::TextWrapped("%s", T(TKEY("debug_no_wetness"), "Idle: Wetness Effects is not loaded."));
		break;
	case Idle::NotOutside:
		ImGui::TextWrapped("%s", T(TKEY("debug_not_outside"), "Idle: waiting for an exterior."));
		break;
	case Idle::NoTerrain:
		ImGui::TextWrapped("%s", T(TKEY("debug_no_terrain"), "Idle: waiting for Snow Cover's terrain map."));
		break;
	case Idle::NoResources:
		ImGui::TextWrapped("%s", T(TKEY("debug_no_resources"), "Idle: GPU resources could not be created."));
		break;
	case Idle::ShaderFailed:
		ImGui::TextWrapped("%s", T(TKEY("debug_shader_failed"), "Idle: the simulation shader failed to compile."));
		break;
	case Idle::Dry:
		ImGui::TextWrapped("%s", T(TKEY("debug_dry"), "Asleep: dry weather and no water left; wakes when rain starts."));
		ImGui::Text(T(TKEY("debug_soil"), "Open-ground soil moisture: %.0f%%"), std::max(soilEstimate, 0.0f) * 100.0f);
		break;
	}
	if (Util::Button(T(TKEY("debug_clear"), "Dry Everything"))) {
		needsClear = true;
		soilEstimate = 0.0f;
	}
}

void RainRunoff::LoadSettings(json& o_json)
{
	settings = o_json;
	const Settings defaults{};
	auto sanitize = [](float& a_value, float a_default, float a_min, float a_max) {
		a_value = std::clamp(std::isfinite(a_value) ? a_value : a_default, a_min, a_max);
	};
	sanitize(settings.RainIntensity, defaults.RainIntensity, 0.0f, 30.0f);
	sanitize(settings.StormIntensity, defaults.StormIntensity, 0.0f, 60.0f);
	sanitize(settings.InfiltrationDry, defaults.InfiltrationDry, 0.0f, 40.0f);
	sanitize(settings.InfiltrationWet, defaults.InfiltrationWet, 0.0f, 20.0f);
	sanitize(settings.SoilCapacity, defaults.SoilCapacity, 1.0f, 60.0f);
	sanitize(settings.SoilDrying, defaults.SoilDrying, 0.0f, 10.0f);
	sanitize(settings.Evaporation, defaults.Evaporation, 0.0f, 20.0f);
	sanitize(settings.MaxWaterDepth, defaults.MaxWaterDepth, 0.5f, 16.0f);
	sanitize(settings.FlowSpeed, defaults.FlowSpeed, 10.0f, 300.0f);
	sanitize(settings.PuddleSlope, defaults.PuddleSlope, 0.02f, 0.5f);
	sanitize(settings.PuddleStart, defaults.PuddleStart, 0.0f, 2.0f);
	sanitize(settings.PuddleFull, defaults.PuddleFull, 0.1f, 8.0f);
	sanitize(settings.Wetness, defaults.Wetness, 0.0f, 1.0f);
	sanitize(settings.Ripples, defaults.Ripples, 0.0f, 2.0f);
	sanitize(settings.SimulationSpeed, defaults.SimulationSpeed, 0.25f, 10.0f);
}

void RainRunoff::SaveSettings(json& o_json)
{
	o_json = settings;
}

void RainRunoff::RestoreDefaultSettings()
{
	settings = {};
}

#undef I18N_KEY_PREFIX
