// Seasonal particles for Seasons: leaves, pollen, petals and seeds in the air around the camera, outdoors.
//
// The pipeline follows Footstep Particles: a structured buffer of particles that a compute pass advances every
// frame, then one instanced quad per slot drawn into the forward target from the BSShaderAccumulator::RenderEffects
// hook, before the engine's own effects. Unlike footsteps there are no spawn events: every slot below the season's
// target count respawns as soon as it dies, at a random point around the camera (autumn leaves mostly under the
// trees of a coarse grid the main thread rebuilds about once a second; dead needles under its conifers).

#include "Features/Seasons.h"

#include "Deferred.h"
#include "Features/Effects11/D3D11StateBackup.h"
#include "Features/TerrainBlending.h"
#include "Features/Wind/Wind.h"
#include "Globals.h"
#include "I18n/I18n.h"
#include "ShaderCache.h"
#include "State.h"
#include "Utils/D3D.h"
#include "Utils/Game.h"
#include "Utils/UI.h"

namespace
{
	// Buffer size; the user cap (ParticleMaxCount) is at most this.
	constexpr uint32_t kParticleSlots = 8000;
	// Particles the season asks for at density 1 under full trees, before the user cap.
	constexpr float kBaseParticleCount = 1500.0f;
	constexpr float kMaxDeltaTime = 0.1f;
	// Longest particle lifetime in SeasonsParticlesCS, plus margin: how long the pass runs on after the season stops asking.
	constexpr float kMaxParticleLife = 16.0f;
	constexpr float kTeleportDistance = 4096.0f;
	// Weather wind 0-1 (and Wind's field) to world units per second: about 4.5 m/s at full strength.
	constexpr float kWindUnits = 320.0f;
	// The turbulence phase wraps here so float time keeps its precision.
	constexpr float kTimeWrap = 6283.1853f;

	constexpr float kTreeCellSize = 512.0f;
	constexpr float kTreeScanInterval = 1.0f;
	// Trees within reach at which a place counts as wooded.
	constexpr float kTreesForFullCover = 40.0f;
	// A single cell's weight is capped so a dense copse does not take every leaf.
	constexpr float kMaxTreesPerCell = 4.0f;
	// Share of the leaves that blow through open ground even in a wood, and the leaf density over open ground.
	constexpr float kOpenLeafShare = 0.2f;

	// Mirror SeasonsParticles::FrameFlag* in SeasonsParticles.hlsli.
	constexpr uint32_t kFrameFlagFog = 1u << 0;
	constexpr uint32_t kFrameFlagSunShadow = 1u << 1;
	constexpr uint32_t kFrameFlagTrees = 1u << 2;

	constexpr uint32_t kShadowLightSlot = 98;

	struct BSShaderAccumulator_RenderEffects
	{
		static void thunk(RE::BSShaderAccumulator* a_accumulator, uint32_t a_renderFlags)
		{
			globals::features::seasons.RenderParticles(a_accumulator);
			func(a_accumulator, a_renderFlags);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// The tree grid walks loaded references, so it runs inside the engine's main update, not at Present.
	struct MainUpdate_UpdateSeasonsTrees
	{
		static void thunk()
		{
			func();
			auto& seasons = globals::features::seasons;
			if (seasons.loaded)
				seasons.UpdateParticleTrees();
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	/** Whether a tree model path names a tree without leaves to drop (dead, burnt, a stump). */
	bool IsLeaflessModel(std::string_view a_model)
	{
		std::string lower(a_model);
		std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		static constexpr std::array<std::string_view, 6> kLeafless{ "dead", "stump", "burnt", "burned", "driftwood", "snag" };
		return std::ranges::any_of(kLeafless, [&](std::string_view a_word) { return lower.find(a_word) != std::string::npos; });
	}

	float4 ToFloat4(const RE::NiColor& a_color)
	{
		return { a_color.red, a_color.green, a_color.blue, 1.0f };
	}

	/** Rain or snow falling in a weather, 0 to 1 (Rainbows' scale: drizzle is lighter than a downpour). */
	float WeatherPrecipitation(const RE::TESWeather* a_weather, RE::TESWeather::WeatherDataFlag a_flag)
	{
		if (!a_weather || !a_weather->data.flags.any(a_flag))
			return 0.0f;
		float density = 0.0f;
		if (a_weather->precipitationData)
			density = a_weather->precipitationData->GetSettingValue(RE::BGSShaderParticleGeometryData::DataID::kParticleDensity).f;
		if (!std::isfinite(density) || density <= 0.0f)
			return 0.6f;
		return std::clamp(density * 0.5f, 0.4f, 1.0f);
	}

	/** Precipitation through a weather transition. */
	float SkyPrecipitation(const RE::Sky* a_sky, RE::TESWeather::WeatherDataFlag a_flag)
	{
		if (!a_sky)
			return 0.0f;
		const float current = WeatherPrecipitation(a_sky->currentWeather, a_flag);
		if (!a_sky->lastWeather)
			return current;
		const float blend = std::isfinite(a_sky->currentWeatherPct) ? std::clamp(a_sky->currentWeatherPct, 0.0f, 1.0f) : 1.0f;
		return std::lerp(WeatherPrecipitation(a_sky->lastWeather, a_flag), current, blend);
	}
}

void Seasons::InstallParticleHooks()
{
	stl::detour_thunk<BSShaderAccumulator_RenderEffects>(REL::RelocationID(99940, 106585));
	stl::write_thunk_call<MainUpdate_UpdateSeasonsTrees>(Util::MainUpdateCallSite());
	logger::info("[Seasons] Installed particle hooks");
}

void Seasons::SetupResources()
{
	auto device = globals::d3d::device;

	particleBuffer = eastl::make_unique<Buffer>(StructuredBufferDesc<Particle>(kParticleSlots, true, false), nullptr, "Seasons::Particles");
	{
		D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
		srvDesc.Format = DXGI_FORMAT_UNKNOWN;
		srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		srvDesc.Buffer.NumElements = kParticleSlots;
		particleBuffer->CreateSRV(srvDesc);

		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Buffer.NumElements = kParticleSlots;
		particleBuffer->CreateUAV(uavDesc);
	}

	particleCounter = eastl::make_unique<Buffer>(StructuredBufferDesc<uint32_t>(1, true, false), nullptr, "Seasons::ParticleLiveCount");
	{
		D3D11_UNORDERED_ACCESS_VIEW_DESC uavDesc{};
		uavDesc.Format = DXGI_FORMAT_UNKNOWN;
		uavDesc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		uavDesc.Buffer.NumElements = 1;
		particleCounter->CreateUAV(uavDesc);
	}

	{
		// Same layout as the counter so CopyResource applies (as HistogramAutoExposure's readback).
		D3D11_BUFFER_DESC readbackDesc{};
		readbackDesc.ByteWidth = sizeof(uint32_t);
		readbackDesc.Usage = D3D11_USAGE_STAGING;
		readbackDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		readbackDesc.StructureByteStride = sizeof(uint32_t);
		readbackDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		for (auto& readback : particleCountReadback) {
			DX::ThrowIfFailed(device->CreateBuffer(&readbackDesc, nullptr, readback.put()));
			Util::SetResourceName(readback.get(), "Seasons::ParticleLiveCountReadback");
		}
	}

	particleConstants = eastl::make_unique<ConstantBuffer>(ConstantBufferDesc<ParticleFrame>(), "Seasons::ParticleFrame");

	{
		D3D11_SAMPLER_DESC samplerDesc{};
		samplerDesc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
		samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
		samplerDesc.MaxAnisotropy = 1;
		samplerDesc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
		samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
		DX::ThrowIfFailed(device->CreateSamplerState(&samplerDesc, particleShadowSampler.put()));
		Util::SetResourceName(particleShadowSampler.get(), "Seasons::ParticleShadowSampler");
	}

	{
		// Target 0: premultiplied colour over the scene, its alpha left alone (as Footstep Particles).
		// Target 1: motion vectors, replaced where a leaf is solid (the shader's alpha there is 0 or 1).
		D3D11_BLEND_DESC blendDesc{};
		blendDesc.IndependentBlendEnable = TRUE;
		auto& color = blendDesc.RenderTarget[0];
		color.BlendEnable = TRUE;
		color.SrcBlend = D3D11_BLEND_ONE;
		color.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		color.BlendOp = D3D11_BLEND_OP_ADD;
		color.SrcBlendAlpha = D3D11_BLEND_ZERO;
		color.DestBlendAlpha = D3D11_BLEND_ONE;
		color.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		color.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
		auto& motion = blendDesc.RenderTarget[1];
		motion.BlendEnable = TRUE;
		motion.SrcBlend = D3D11_BLEND_SRC_ALPHA;
		motion.DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
		motion.BlendOp = D3D11_BLEND_OP_ADD;
		motion.SrcBlendAlpha = D3D11_BLEND_ZERO;
		motion.DestBlendAlpha = D3D11_BLEND_ONE;
		motion.BlendOpAlpha = D3D11_BLEND_OP_ADD;
		motion.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN;
		DX::ThrowIfFailed(device->CreateBlendState(&blendDesc, particleBlendState.put()));
		Util::SetResourceName(particleBlendState.get(), "Seasons::ParticleBlendState");
	}

	{
		D3D11_RASTERIZER_DESC rasterizerDesc{};
		rasterizerDesc.FillMode = D3D11_FILL_SOLID;
		rasterizerDesc.CullMode = D3D11_CULL_NONE;
		rasterizerDesc.DepthClipEnable = TRUE;
		DX::ThrowIfFailed(device->CreateRasterizerState(&rasterizerDesc, particleRasterizerState.put()));
		Util::SetResourceName(particleRasterizerState.get(), "Seasons::ParticleRasterizerState");
	}

	{
		// No depth test: the pixel shader fades against the scene depth itself (soft particles).
		D3D11_DEPTH_STENCIL_DESC depthDesc{};
		depthDesc.DepthEnable = FALSE;
		depthDesc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
		depthDesc.DepthFunc = D3D11_COMPARISON_ALWAYS;
		DX::ThrowIfFailed(device->CreateDepthStencilState(&depthDesc, particleDepthState.put()));
		Util::SetResourceName(particleDepthState.get(), "Seasons::ParticleDepthStencilState");
	}

	particleClearRequested = true;
}

void Seasons::ClearShaderCache()
{
	particleCS = nullptr;
	particleVS = nullptr;
	particlePS = nullptr;
	particleShadersFailed = false;
}

void Seasons::GameReset()
{
	particleClearRequested = true;
	hasParticleCamera = false;
	treeScanTimer = kTreeScanInterval;
	std::scoped_lock lock(treeGridMutex);
	pendingTreeGrid = {};
	++pendingTreeGridVersion;
}

ID3D11ComputeShader* Seasons::GetParticleCS()
{
	if (!particleCS && !particleShadersFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::terrainBlending.loaded)
			defines.push_back({ "TERRAIN_BLENDING", nullptr });
		particleCS.attach(static_cast<ID3D11ComputeShader*>(Util::CompileShader(L"Data\\Shaders\\Seasons\\SeasonsParticlesCS.hlsl", defines, "cs_5_0")));
		particleShadersFailed = !particleCS;
	}
	return particleCS.get();
}

ID3D11VertexShader* Seasons::GetParticleVS()
{
	if (!particleVS && !particleShadersFailed) {
		particleVS.attach(static_cast<ID3D11VertexShader*>(Util::CompileShader(L"Data\\Shaders\\Seasons\\SeasonsParticlesVS.hlsl", {}, "vs_5_0")));
		particleShadersFailed = !particleVS;
	}
	return particleVS.get();
}

ID3D11PixelShader* Seasons::GetParticlePS()
{
	if (!particlePS && !particleShadersFailed) {
		std::vector<std::pair<const char*, const char*>> defines;
		if (globals::features::terrainBlending.loaded)
			defines.push_back({ "TERRAIN_BLENDING", nullptr });
		particlePS.attach(static_cast<ID3D11PixelShader*>(Util::CompileShader(L"Data\\Shaders\\Seasons\\SeasonsParticlesPS.hlsl", defines, "ps_5_0")));
		particleShadersFailed = !particlePS;
	}
	return particlePS.get();
}

float4 Seasons::GetParticleCurves() const
{
	switch (particlePreview) {
	case 1:
		return { 1.0f, 0.0f, 0.0f, 0.0f };
	case 2:
		return { 0.0f, 1.0f, 0.0f, 0.0f };
	case 3:
		return { 0.0f, 0.0f, 1.0f, 0.0f };
	case 4:
		return { 0.0f, 0.0f, 0.0f, 1.0f };
	default:
		return GetCurves(debugMonth >= 0.0f ? debugMonth : GetMonth());
	}
}

void Seasons::FillTreeGrid(GPUSettings& a_data) const
{
	static_assert(std::size(GPUSettings{}.TreeNeedle) == kTreeCells / 4);
	if (!treeGrid.valid)
		return;
	a_data.TreeGrid = { treeGrid.origin.x, treeGrid.origin.y, 1.0f / kTreeCellSize, 1.0f };
	std::copy(std::begin(treeGrid.needle), std::end(treeGrid.needle), std::begin(a_data.TreeNeedle));
}

void Seasons::UpdateParticleTrees()
{
	if (!settings.Enabled || !settings.Particles || !settings.ParticleLeaves)
		return;
	const float frameTime = RE::GetSecondsSinceLastFrame();
	treeScanTimer += std::isfinite(frameTime) ? std::clamp(frameTime, 0.0f, kMaxDeltaTime) : 0.0f;
	if (treeScanTimer < kTreeScanInterval)
		return;
	treeScanTimer = 0.0f;

	TreeGridData grid{};
	auto* player = RE::PlayerCharacter::GetSingleton();
	auto* tes = RE::TES::GetSingleton();
	if (player && tes && !Util::IsInterior()) {
		const auto center = player->GetPosition();
		constexpr float kHalfExtent = kTreeCellSize * static_cast<float>(kTreeGridSize / 2);
		grid.origin = { std::floor(center.x / kTreeCellSize) * kTreeCellSize - kHalfExtent, std::floor(center.y / kTreeCellSize) * kTreeCellSize - kHalfExtent };

		std::array<float, kTreeCells> counts{};
		std::array<float, kTreeCells> heights{};
		std::array<float, kTreeCells> conifers{};
		uint32_t coniferTotal = 0;
		tes->ForEachReferenceInRange(player, kHalfExtent, [&](RE::TESObjectREFR* a_ref) {
			if (!a_ref || a_ref->IsDisabled() || a_ref->IsDeleted())
				return RE::BSContainer::ForEachResult::kContinue;
			auto* base = a_ref->GetBaseObject();
			if (!base || base->GetFormType() != RE::FormType::Tree)
				return RE::BSContainer::ForEachResult::kContinue;
			auto [it, inserted] = scanEvergreenTrees.try_emplace(base->GetFormID(), std::uint8_t{ 0 });
			if (inserted) {
				const auto* model = static_cast<const RE::TESObjectTREE*>(base)->GetModel();
				it->second = static_cast<std::uint8_t>((model && IsEvergreenModel(model) ? 1u : 0u) | (!model || IsLeaflessModel(model) ? 2u : 0u));
			}
			// Conifers shed dead needles whatever their colour; leafless trees drop nothing.
			if (it->second & 2u)
				return RE::BSContainer::ForEachResult::kContinue;
			const auto position = a_ref->GetPosition();
			const auto cellX = static_cast<int32_t>(std::floor((position.x - grid.origin.x) / kTreeCellSize));
			const auto cellY = static_cast<int32_t>(std::floor((position.y - grid.origin.y) / kTreeCellSize));
			if (cellX < 0 || cellY < 0 || cellX >= static_cast<int32_t>(kTreeGridSize) || cellY >= static_cast<int32_t>(kTreeGridSize) || !std::isfinite(position.z))
				return RE::BSContainer::ForEachResult::kContinue;
			const auto cell = static_cast<size_t>(cellY) * kTreeGridSize + static_cast<size_t>(cellX);
			counts[cell] += 1.0f;
			heights[cell] += position.z;
			if (it->second & 1u) {
				conifers[cell] += 1.0f;
				++coniferTotal;
			}
			++grid.trees;
			return RE::BSContainer::ForEachResult::kContinue;
		});

		float total = 0.0f;
		std::array<float, kTreeCells> cdf{};
		for (size_t cell = 0; cell < kTreeCells; ++cell) {
			total += std::min(counts[cell], kMaxTreesPerCell);
			cdf[cell] = total;
		}
		if (total > 0.0f) {
			for (size_t cell = 0; cell < kTreeCells; ++cell) {
				// The last entry is pushed past 1 so a random number just under 1 never runs off the end.
				const float value = cell + 1 == kTreeCells ? 1.001f : cdf[cell] / total;
				const float baseZ = counts[cell] > 0.0f ? heights[cell] / counts[cell] : center.z;
				reinterpret_cast<float*>(grid.cdf)[cell] = value;
				reinterpret_cast<float*>(grid.baseZ)[cell] = baseZ;
				reinterpret_cast<float*>(grid.needle)[cell] = counts[cell] > 0.0f ? conifers[cell] / counts[cell] : 0.0f;
			}
			grid.coverage = std::clamp(static_cast<float>(grid.trees) / kTreesForFullCover, 0.0f, 1.0f);
			grid.needleShare = static_cast<float>(coniferTotal) / static_cast<float>(std::max(grid.trees, 1u));
			grid.valid = true;
		}
	}

	std::scoped_lock lock(treeGridMutex);
	pendingTreeGrid = grid;
	++pendingTreeGridVersion;
}

void Seasons::RenderParticles(RE::BSShaderAccumulator* a_accumulator)
{
	if (!loaded || !a_accumulator)
		return;
	if (!settings.Enabled || !settings.Particles) {
		// Frozen particles would reappear at their old positions when switched back on.
		particleClearRequested = true;
		hasParticleCamera = false;
		return;
	}

	auto state = globals::state;
	if (!state || !state->inWorld || !globals::shaderCache->IsEnabled() || state->IsPausedOrMenuOpen(globals::game::ui))
		return;
	if (state->permutationData.ExtraShaderDescriptor & static_cast<uint32_t>(State::ExtraShaderDescriptors::IsReflections))
		return;

	auto smState = globals::game::smState;
	const auto* accumulatorData = a_accumulator->GetRuntimeData();
	if (!accumulatorData || accumulatorData->firstPerson || !smState || accumulatorData->activeShadowSceneNode != smState->shadowSceneNode[0])
		return;

	if (lastParticleFrame == state->frameCount)
		return;
	lastParticleFrame = state->frameCount;

	if (Util::IsInterior()) {
		particleClearRequested = true;
		hasParticleCamera = false;
		return;
	}
	if (auto water = RE::TESWaterSystem::GetSingleton(); water && water->playerUnderwater)
		return;
	if (!particleBuffer || !particleCounter || !particleConstants)
		return;

	const float frameTime = RE::GetSecondsSinceLastFrame();
	const float deltaTime = std::isfinite(frameTime) ? std::clamp(frameTime, 0.0f, kMaxDeltaTime) : 0.0f;
	particleTime = std::fmod(particleTime + deltaTime, kTimeWrap);

	const RE::NiPoint3 camera = Util::GetEyePosition();
	bool clear = particleClearRequested;
	if (hasParticleCamera && camera.GetDistance(lastParticleCamera) > kTeleportDistance)
		clear = true;
	lastParticleCamera = camera;
	hasParticleCamera = true;

	const uint32_t slotCount = std::clamp(settings.ParticleMaxCount, 1u, kParticleSlots);
	if (slotCount != particleSlotCount) {
		particleSlotCount = slotCount;
		clear = true;
	}

	{
		std::scoped_lock lock(treeGridMutex);
		if (pendingTreeGridVersion != treeGridVersion) {
			treeGrid = pendingTreeGrid;
			treeGridVersion = pendingTreeGridVersion;
		}
	}

	const auto* sky = globals::game::sky;
	const float rain = SkyPrecipitation(sky, RE::TESWeather::WeatherDataFlag::kRainy);
	const float snow = SkyPrecipitation(sky, RE::TESWeather::WeatherDataFlag::kSnow);
	const float distance = settings.ParticleDistance;

	ParticleFrame frame{};

	// Wind around the camera: Wind's gust field when it is loaded, else the weather's uniform wind.
	bool hasWind = false;
	if (const auto& wind = globals::features::wind; wind.loaded) {
		std::array<float3, 9> positions;
		std::array<Wind::PublishedWindSample, 9> samples;
		for (int y = 0; y < 3; ++y)
			for (int x = 0; x < 3; ++x)
				positions[y * 3 + x] = { camera.x + (x - 1) * distance, camera.y + (y - 1) * distance, camera.z };
		if (wind.SamplePublishedWind(positions, samples)) {
			for (size_t i = 0; i < samples.size(); ++i) {
				const auto& velocity = samples[i].finalVelocity;
				const float gust = std::clamp(samples[i].ambientGust + samples[i].transientIntensity, 0.0f, 1.0f);
				frame.Wind[i] = { velocity.x * kWindUnits, velocity.y * kWindUnits, std::isfinite(gust) ? gust : 0.0f, 0.0f };
			}
			hasWind = true;
		}
	}
	if (!hasWind && sky && std::isfinite(sky->windSpeed) && std::isfinite(sky->windAngle)) {
		// Counter-clockwise from +X, the convention Wind and Tree Wind use.
		const float speed = std::clamp(sky->windSpeed, 0.0f, 1.0f) * kWindUnits;
		for (auto& sample : frame.Wind)
			sample = { std::cos(sky->windAngle) * speed, std::sin(sky->windAngle) * speed, 0.0f, 0.0f };
	}
	for (auto& sample : frame.Wind)
		if (!std::isfinite(sample.x) || !std::isfinite(sample.y))
			sample = {};
	const float windSpeed = std::clamp(std::hypot(frame.Wind[4].x, frame.Wind[4].y) / kWindUnits, 0.0f, 1.5f);
	frame.WindGrid = { camera.x - distance, camera.y - distance, 1.0f / distance, windSpeed };

	// How many of each kind the season asks for, 0 to about 1.
	const float4 curves = GetParticleCurves();
	const bool trees = treeGrid.valid && treeGrid.trees > 0;
	const float coverage = trees ? treeGrid.coverage : 0.0f;
	const float dry = (1.0f - rain) * (1.0f - snow);
	float4 densities{
		settings.ParticleLeaves ? curves.z * (kOpenLeafShare + (1.0f - kOpenLeafShare) * coverage) * (1.0f + 0.75f * windSpeed) * (1.0f - 0.4f * rain) * (1.0f - 0.5f * snow) : 0.0f,
		settings.ParticlePollen ? curves.x * 0.45f * dry * dry : 0.0f,
		settings.ParticlePollen ? curves.x * 0.1f * dry : 0.0f,
		settings.ParticleSeeds ? curves.y * 0.3f * dry * dry : 0.0f
	};
	const float total = densities.x + densities.y + densities.z + densities.w;
	const float wanted = kBaseParticleCount * settings.ParticleDensity * total;
	const uint32_t activeCount = std::isfinite(wanted) ? std::min(slotCount, static_cast<uint32_t>(std::max(wanted, 0.0f))) : 0u;

	particleDebug.activeCount = activeCount;
	particleDebug.densities = densities;
	particleDebug.windSpeed = windSpeed;
	particleDebug.rain = rain;
	particleDebug.snow = snow;

	particleIdleTime = activeCount > 0 ? 0.0f : particleIdleTime + deltaTime;
	if (particleIdleTime > kMaxParticleLife && !clear) {
		particleDebug.liveCount = 0;
		return;
	}

	if (total > 0.0f)
		frame.Shares = { densities.x / total, (densities.x + densities.y) / total, (densities.x + densities.y + densities.z) / total, 1.0f };
	else
		frame.Shares = { 1.0f, 1.0f, 1.0f, 1.0f };

	if (auto sceneNode = smState->shadowSceneNode[0]) {
		if (auto& fog = sceneNode->GetRuntimeData().fogProperty) {
			const float range = fog->farDistance - fog->nearDistance;
			if (range > 1.0f && std::isfinite(range)) {
				frame.FogParams = { fog->nearDistance / range, 1.0f / range, std::max(fog->power, 0.0f), std::clamp(fog->clamp, 0.0f, 1.0f) };
				frame.FogNearColor = ToFloat4(fog->nearColor);
				frame.FogFarColor = ToFloat4(fog->farColor);
				const bool colorsMissing = frame.FogNearColor.x + frame.FogNearColor.y + frame.FogNearColor.z + frame.FogFarColor.x + frame.FogFarColor.y + frame.FogFarColor.z <= 0.0f;
				if (colorsMissing && sky) {
					frame.FogNearColor = ToFloat4(sky->skyColor[RE::TESWeather::ColorTypes::kFogNear]);
					frame.FogFarColor = ToFloat4(sky->skyColor[RE::TESWeather::ColorTypes::kFogFar]);
				}
				frame.FrameFlags |= kFrameFlagFog;
			}
		}
	}

	if (trees) {
		frame.FrameFlags |= kFrameFlagTrees;
		frame.TreeGrid = { treeGrid.origin.x, treeGrid.origin.y, 1.0f / kTreeCellSize, kTreeCellSize };
		std::copy(std::begin(treeGrid.cdf), std::end(treeGrid.cdf), std::begin(frame.TreeCdf));
		std::copy(std::begin(treeGrid.baseZ), std::end(treeGrid.baseZ), std::begin(frame.TreeBaseZ));
		std::copy(std::begin(treeGrid.needle), std::end(treeGrid.needle), std::begin(frame.TreeNeedle));
	}
	frame.Params = { distance, settings.ParticleSize, deltaTime, particleTime };
	frame.Params2 = { trees ? kOpenLeafShare / (kOpenLeafShare + (1.0f - kOpenLeafShare) * coverage) : 1.0f, rain, std::clamp(curves.z, 0.0f, 1.0f), 0.0f };
	frame.Params3 = { trees ? treeGrid.needleShare : 0.0f, 0.0f, 0.0f, 0.0f };
	frame.ActiveCount = activeCount;
	frame.SlotCount = slotCount;
	particleFrameSeed = particleFrameSeed * 1664525u + 1013904223u;
	frame.FrameSeed = particleFrameSeed;

	DispatchParticles(frame, clear);
}

void Seasons::DispatchParticles(const ParticleFrame& a_frame, bool a_clear)
{
	auto context = globals::d3d::context;
	auto renderer = globals::game::renderer;
	if (!context || !renderer)
		return;

	auto computeShader = GetParticleCS();
	auto vertexShader = GetParticleVS();
	auto pixelShader = GetParticlePS();
	if (!computeShader || !vertexShader || !pixelShader)
		return;

	auto& runtimeData = renderer->GetRuntimeData();
	auto mainTarget = runtimeData.renderTargets[globals::deferred->forwardRenderTargets[0]];
	auto motionTarget = runtimeData.renderTargets[RE::RENDER_TARGETS::kMOTION_VECTOR];
	auto sceneDepth = Util::GetCurrentSceneDepthSRV(false);
	if (!mainTarget.RTV || !mainTarget.texture || !sceneDepth)
		return;

	D3D11_TEXTURE2D_DESC textureDesc{};
	mainTarget.texture->GetDesc(&textureDesc);
	bool writeMotion = motionTarget.RTV && motionTarget.texture;
	if (writeMotion) {
		D3D11_TEXTURE2D_DESC motionDesc{};
		motionTarget.texture->GetDesc(&motionDesc);
		writeMotion = motionDesc.Width == textureDesc.Width && motionDesc.Height == textureDesc.Height;
	}
	const float2 resolution = Util::ConvertToDynamic(float2{ static_cast<float>(textureDesc.Width), static_cast<float>(textureDesc.Height) });

	// This frame's sun cascades, or none (then particles are unshadowed, as in an overcast or night sky without shadows).
	ID3D11ShaderResourceView* shadowMap = globals::deferred->GetDirectionalShadowMap();
	ID3D11ShaderResourceView* shadowLights = globals::deferred->directionalShadowLights ? globals::deferred->directionalShadowLights->srv.get() : nullptr;

	ParticleFrame frame = a_frame;
	if (shadowMap && shadowLights)
		frame.FrameFlags |= kFrameFlagSunShadow;
	frame.Params2.w = resolution.y;
	particleConstants->Update(frame);

	Effects11Util::D3D11FullStateBackup backup;
	backup.Save(context);

	auto profiler = globals::profiler;
	profiler->BeginPass("Seasons::Particles");

	const UINT zeros[4] = {};
	if (a_clear) {
		context->ClearUnorderedAccessViewUint(particleBuffer->uav.get(), zeros);
		particleClearRequested = false;
	}
	context->ClearUnorderedAccessViewUint(particleCounter->uav.get(), zeros);

	// The scene depth may still be bound as the depth target.
	context->OMSetRenderTargets(0, nullptr, nullptr);

	ID3D11Buffer* frameBuffer = particleConstants->CB();
	ID3D11Buffer* perFrame = *globals::game::perFrame.get();
	ID3D11Buffer* sharedBuffers[2] = { globals::state->sharedDataCB->CB(), globals::state->featureDataCB->CB() };

	{
		ID3D11ShaderResourceView* resources[2] = { sceneDepth, shadowMap };
		ID3D11UnorderedAccessView* uavs[2] = { particleBuffer->uav.get(), particleCounter->uav.get() };
		ID3D11SamplerState* sampler = particleShadowSampler.get();
		context->CSSetConstantBuffers(0, 1, &frameBuffer);
		context->CSSetConstantBuffers(5, 2, sharedBuffers);
		context->CSSetConstantBuffers(12, 1, &perFrame);
		context->CSSetShaderResources(0, 2, resources);
		context->CSSetShaderResources(kShadowLightSlot, 1, &shadowLights);
		context->CSSetSamplers(0, 1, &sampler);
		context->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
		context->CSSetShader(computeShader, nullptr, 0);
		context->Dispatch((frame.SlotCount + 63) / 64, 1, 1);

		// The particle buffer is read by the vertex shader next.
		ID3D11UnorderedAccessView* nullUAVs[2] = {};
		context->CSSetUnorderedAccessViews(0, 2, nullUAVs, nullptr);
	}

	const D3D11_VIEWPORT viewport{ 0.0f, 0.0f, resolution.x, resolution.y, 0.0f, 1.0f };
	context->RSSetViewports(1, &viewport);

	ID3D11RenderTargetView* renderTargets[2] = { mainTarget.RTV, writeMotion ? motionTarget.RTV : nullptr };
	context->OMSetRenderTargets(writeMotion ? 2 : 1, renderTargets, nullptr);
	context->OMSetBlendState(particleBlendState.get(), nullptr, 0xFFFFFFFF);
	context->OMSetDepthStencilState(particleDepthState.get(), 0);
	context->RSSetState(particleRasterizerState.get());
	context->IASetInputLayout(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	ID3D11ShaderResourceView* particleSRV = particleBuffer->srv.get();
	context->VSSetConstantBuffers(0, 1, &frameBuffer);
	context->VSSetConstantBuffers(12, 1, &perFrame);
	context->VSSetShaderResources(0, 1, &particleSRV);
	context->VSSetShader(vertexShader, nullptr, 0);

	context->PSSetConstantBuffers(0, 1, &frameBuffer);
	context->PSSetConstantBuffers(5, 1, sharedBuffers);
	context->PSSetConstantBuffers(12, 1, &perFrame);
	context->PSSetShaderResources(0, 1, &sceneDepth);
	context->PSSetShader(pixelShader, nullptr, 0);

	context->DrawInstanced(4, frame.SlotCount, 0, 0);

	profiler->EndPass();
	backup.Restore(context);

	ReadBackParticleCount(context);
	particleDebug.renderedFrames++;
}

void Seasons::ReadBackParticleCount(ID3D11DeviceContext* a_context)
{
	// Only while the Debug section is on screen: copying back costs a little every frame.
	if (globals::state->frameCount - particleDebug.readbackRequestFrame > 30)
		return;
	const uint32_t index = particleDebug.readbackIndex % particleCountReadback.size();
	a_context->CopyResource(particleCountReadback[index].get(), particleCounter->resource.get());
	// The oldest copy, two frames back, has usually landed; if not, keep the last count.
	const uint32_t oldest = (index + 1) % particleCountReadback.size();
	D3D11_MAPPED_SUBRESOURCE mapped{};
	if (SUCCEEDED(a_context->Map(particleCountReadback[oldest].get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) {
		particleDebug.liveCount = *static_cast<const uint32_t*>(mapped.pData);
		a_context->Unmap(particleCountReadback[oldest].get(), 0);
	}
	++particleDebug.readbackIndex;
}

#define I18N_KEY_PREFIX "feature.seasons."

void Seasons::DrawParticleDebug()
{
	ImGui::SeparatorText(T(TKEY("debug_particles"), "Seasonal Particles"));
	particleDebug.readbackRequestFrame = globals::state->frameCount;

	ImGui::Text(T(TKEY("debug_particle_count"), "Live: %u  Asked for: %u  Cap: %u"), particleDebug.liveCount, particleDebug.activeCount, settings.ParticleMaxCount);
	ImGui::Text(T(TKEY("debug_particle_densities"), "Leaves %.2f  Pollen %.2f  Petals %.2f  Seeds %.2f"), particleDebug.densities.x, particleDebug.densities.y, particleDebug.densities.z, particleDebug.densities.w);
	ImGui::Text(T(TKEY("debug_particle_weather"), "Wind %.2f  Rain %.2f  Snow %.2f"), particleDebug.windSpeed, particleDebug.rain, particleDebug.snow);
	ImGui::Text(T(TKEY("debug_particle_trees"), "Trees around the player: %u (cover %.2f, conifers %.2f)"), treeGrid.trees, treeGrid.coverage, treeGrid.needleShare);
	ImGui::Text(T(TKEY("debug_particle_frames"), "Rendered frames: %llu"), particleDebug.renderedFrames);

	const char* previews[] = {
		T(TKEY("debug_particle_preview_calendar"), "Calendar"),
		T(TKEY("debug_particle_preview_spring"), "Spring"),
		T(TKEY("debug_particle_preview_summer"), "Late Summer"),
		T(TKEY("debug_particle_preview_autumn"), "Autumn"),
		T(TKEY("debug_particle_preview_winter"), "Winter")
	};
	ImGui::Combo(T(TKEY("debug_particle_preview"), "Particle Season"), &particlePreview, previews, static_cast<int>(std::size(previews)));
	if (auto _tt = Util::HoverTooltipWrapper())
		ImGui::Text("%s", T(TKEY("debug_particle_preview_tooltip"), "Shows one season's particles at full strength, whatever the calendar says. Foliage colours are not affected. Not saved."));
}

#undef I18N_KEY_PREFIX
