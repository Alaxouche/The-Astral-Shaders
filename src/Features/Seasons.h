#pragma once

#include "Buffer.h"

#include <mutex>
#include <string>

/**
 * @brief Seasons: foliage follows the in-game calendar, without swapping textures.
 *
 * The CPU turns the calendar month into four season curves (spring, late-summer dryness, autumn, winter) and
 * the shaders shift the hue and saturation of green foliage accordingly: deciduous leaves turn yellow, orange
 * and red in Hearthfire and Frostfall and brown in winter, grass ripens to straw. Blue-green needles mostly
 * keep their colour. A coarse world-space noise lets groves turn at different times and in different colours.
 * Applies to trees and their LOD, grass, and TruePBR foliage materials. Snow Cover's altitude tint near the
 * snow line still applies on top.
 *
 * Seasonal particles (Seasons/SeasonsParticles.cpp) add the season to the air around the camera outdoors: falling
 * leaves in autumn, gathered under deciduous trees, pollen and petals in spring and drifting seeds in late summer.
 * A compute pass spawns, simulates and lights them; they are drawn in the effects pass like Footstep Particles.
 */
struct Seasons : Feature
{
	virtual inline std::string GetName() override { return "Seasons"; }
	virtual std::string GetDisplayName() override { return T("feature.seasons.name", "Seasons"); }
	virtual inline std::string GetShortName() override { return "Seasons"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kLandscapeAndTextures; }
	virtual inline std::string_view GetShaderDefineName() override { return "SEASONS"; }
	virtual inline bool HasShaderDefine(RE::BSShader::Type a_type) override
	{
		return a_type == RE::BSShader::Type::Lighting || a_type == RE::BSShader::Type::Grass || a_type == RE::BSShader::Type::DistantTree;
	}

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return {
			T("feature.seasons.description", "Trees and grass follow the calendar: fresh green in spring, ripening grass in late summer, yellow, orange and red leaves in autumn and dormant browns in winter."),
			{ T("feature.seasons.key_feature_1", "Driven by the in-game month, no texture swaps"),
				T("feature.seasons.key_feature_2", "Groves turn at different times and in different colours"),
				T("feature.seasons.key_feature_3", "Evergreen needles keep most of their colour"),
				T("feature.seasons.key_feature_4", "Trees, tree LOD, grass and TruePBR foliage"),
				T("feature.seasons.key_feature_5", "Falling leaves, pollen and drifting seeds that follow the season and the wind") }
		};
	}

	/** @brief Persisted user settings. */
	struct Settings
	{
		bool Enabled = true;
		bool AffectTrees = true;
		/** @brief Pines, spruces, firs... keep their green (recognised by model name). Off: every tree turns in autumn. */
		bool KeepConifersGreen = false;
		/** @brief Distant tree billboards and object LOD trees. LOD atlases cannot tell conifers apart, so leave it off with KeepConifersGreen. */
		bool AffectTreeLOD = true;
		bool AffectGrass = true;
		/** @brief Strength of each season's change, 0 to 1. */
		float SpringStrength = 0.5f;
		float SummerStrength = 0.5f;
		float AutumnStrength = 1.0f;
		float WinterStrength = 0.75f;
		/** @brief How far apart groves change, in world units (about 70 units per metre). */
		float PatchSize = 2048.0f;
		/** @brief Seasonal particles around the camera, outdoors only. */
		bool Particles = true;
		/** @brief Autumn: falling leaves, gathered under deciduous trees. */
		bool ParticleLeaves = true;
		/** @brief Spring: pollen and a few petals. */
		bool ParticlePollen = true;
		/** @brief Late summer: drifting seeds and fluff. */
		bool ParticleSeeds = true;
		/** @brief Multiplies how many particles the season asks for, 0 to 2. */
		float ParticleDensity = 1.0f;
		/** @brief Multiplies particle size, 0.5 to 2. */
		float ParticleSize = 1.0f;
		/** @brief Particles live within this distance of the camera, in world units. */
		float ParticleDistance = 2500.0f;
		/** @brief Hard cap on live particles. */
		uint32_t ParticleMaxCount = 2000;
	};

	Settings settings;

	/** @brief GPU data, mirrored by SeasonsSettings in SharedData.hlsli (appended after Living Windows). */
	struct alignas(16) GPUSettings
	{
		/** x spring, y late-summer dryness, z autumn, w winter: curve times strength, 0 to 1. */
		float4 Amounts;
		uint Flags;
		float InvPatchSize;
		float2 Pad;
		/** xy world origin of the tree grid, z 1 / cell size, w 1 when the grid holds a scan. */
		float4 TreeGrid;
		/** Conifer share per tree grid cell (16x16, row-major), for needle litter on the ground. */
		float4 TreeNeedle[64];
	};
	static_assert(sizeof(GPUSettings) == 32 + 16 + 64 * 16);

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void PostPostLoad() override;
	/** @brief Forgets the tree classification: forms belong to the loaded data. */
	virtual void DataLoaded() override;
	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	/** @brief Drops the particles and the tree grid: they belong to the scene being left. */
	virtual void GameReset() override;

	/**
	 * @brief Flags the Lighting pass's tree as evergreen (pine, fir, spruce...) in ExtraShaderDescriptor, or clears the flag.
	 * @param a_pass The Lighting pass about to be set up.
	 */
	void UpdatePermutation(RE::BSRenderPass* a_pass);

	/** @brief Season amounts for this frame, cheap enough for every shared-data upload. */
	GPUSettings GetCommonBufferData();

	/**
	 * @brief Simulates and draws the seasonal particles once per frame, before the engine's own effects.
	 * @param a_accumulator The accumulator whose effects pass is about to run; only the main scene's is used.
	 * @note Render thread, from the BSShaderAccumulator::RenderEffects hook.
	 */
	void RenderParticles(RE::BSShaderAccumulator* a_accumulator);

	/**
	 * @brief Rebuilds the grid of deciduous trees around the player that autumn leaves spawn under, about once a second.
	 * @note Main thread, from the engine's main update: it walks loaded references.
	 */
	void UpdateParticleTrees();
	/** @brief Copies the render-thread tree grid's conifer shares into the GPU settings (needle litter). */
	void FillTreeGrid(GPUSettings& a_data) const;

	/** @brief One particle, mirrored by SeasonsParticles::Particle in SeasonsParticles.hlsli. */
	struct alignas(16) Particle
	{
		float3 Position;
		float Age;
		float3 Velocity;
		float Lifetime;
		float3 Color;
		float Alpha;
		uint32_t Packed;
		uint32_t Seed;
		float Spin;
		float Size;
	};
	static_assert(sizeof(Particle) == 64);

	/** @brief Grid of deciduous trees around the player: 16 x 16 cells of 512 units. */
	static constexpr uint32_t kTreeGridSize = 16;
	static constexpr uint32_t kTreeCells = kTreeGridSize * kTreeGridSize;

	/** @brief Per-frame particle constants, mirrored by the ParticleFrame cbuffer in SeasonsParticles.hlsli. */
	struct alignas(16) ParticleFrame
	{
		float4 FogNearColor;
		float4 FogFarColor;
		float4 FogParams;
		float4 Wind[9];
		float4 WindGrid;
		float4 TreeGrid;
		float4 Shares;
		float4 Params;
		float4 Params2;
		float4 Params3;
		uint32_t ActiveCount;
		uint32_t SlotCount;
		uint32_t FrameSeed;
		uint32_t FrameFlags;
		float4 TreeCdf[kTreeCells / 4];
		float4 TreeBaseZ[kTreeCells / 4];
		float4 TreeNeedle[kTreeCells / 4];
	};
	static_assert(sizeof(ParticleFrame) % 16 == 0);

private:
	/** @brief The calendar month as 0 (start of Morning Star) to 12; -1 without a calendar. */
	static float GetMonth();
	/** @brief Raw season curves (spring, dryness, autumn, winter) for a month, before strengths. */
	static float4 GetCurves(float a_month);

	// Debug only, not saved: a month to show instead of the calendar's (-1 = calendar).
	float debugMonth = -1.0f;
	// Debug only, not saved: 0 follows the calendar, 1 spring, 2 late summer, 3 autumn, 4 winter.
	int particlePreview = 0;
	/** Vegetation class of a base form, from its model path. */
	enum class Vegetation : std::uint8_t
	{
		None,
		Broadleaf,
		Evergreen,
		Foliage,
		Grass,
		Stone,  ///< Rock, cliff and old masonry: Wetness Effects grows moss and lichen on it
	};
	/** Base form -> vegetation class (trees, and statics/flora whose model names a plant). Render thread only. */
	ankerl::unordered_dense::map<RE::FormID, Vegetation> evergreenTrees;
	/** @brief Whether a non-tree model path names seasonal vegetation (bush, fern, ivy...). */
	static bool IsFoliageModel(std::string_view a_model);
	/** @brief Whether a static's model path names bare rock or old stonework (moss and lichen grow there). */
	static bool IsStoneModel(std::string_view a_model);
	/** @brief Whether a tree model path names a conifer. */
	static bool IsEvergreenModel(std::string_view a_model);

	/** @brief Trees around the player, with their conifer share, built on the main thread and read on the render thread. */
	struct TreeGridData
	{
		float2 origin{};
		float4 cdf[kTreeCells / 4]{};
		float4 baseZ[kTreeCells / 4]{};
		/** Share of conifers per cell: that share of the foliage falling there is dead needles. */
		float4 needle[kTreeCells / 4]{};
		/** Share of conifers among all the trees around the player. */
		float needleShare = 0.0f;
		/** 0 without trees nearby, 1 in a wood. */
		float coverage = 0.0f;
		uint32_t trees = 0;
		bool valid = false;
	};

	/** @brief Live particle counts read back from the GPU a few frames late, only while the Debug section is open. */
	struct ParticleDebug
	{
		uint32_t liveCount = 0;
		uint32_t activeCount = 0;
		float4 densities{};
		float windSpeed = 0.0f;
		float rain = 0.0f;
		float snow = 0.0f;
		uint64_t renderedFrames = 0;
		uint32_t readbackRequestFrame = 0;
		uint32_t readbackIndex = 0;
	};

	/** @brief Hooks the effects pass (drawing) and the main update (tree grid). */
	void InstallParticleHooks();
	/** @brief Settings, Debug section rows for the particles. */
	void DrawParticleDebug();
	/** @brief Season curves the particles follow: the calendar's, or the Debug preview's. */
	float4 GetParticleCurves() const;
	void DispatchParticles(const ParticleFrame& a_frame, bool a_clear);
	void ReadBackParticleCount(ID3D11DeviceContext* a_context);
	ID3D11ComputeShader* GetParticleCS();
	ID3D11VertexShader* GetParticleVS();
	ID3D11PixelShader* GetParticlePS();

	eastl::unique_ptr<Buffer> particleBuffer;
	eastl::unique_ptr<Buffer> particleCounter;
	eastl::unique_ptr<ConstantBuffer> particleConstants;
	std::array<winrt::com_ptr<ID3D11Buffer>, 3> particleCountReadback;
	winrt::com_ptr<ID3D11SamplerState> particleShadowSampler;
	winrt::com_ptr<ID3D11BlendState> particleBlendState;
	winrt::com_ptr<ID3D11RasterizerState> particleRasterizerState;
	winrt::com_ptr<ID3D11DepthStencilState> particleDepthState;
	winrt::com_ptr<ID3D11ComputeShader> particleCS;
	winrt::com_ptr<ID3D11VertexShader> particleVS;
	winrt::com_ptr<ID3D11PixelShader> particlePS;
	bool particleShadersFailed = false;

	bool particleClearRequested = true;
	uint32_t particleSlotCount = 0;
	uint32_t particleFrameSeed = 0x9E3779B9u;
	uint32_t lastParticleFrame = UINT32_MAX;
	float particleTime = 0.0f;
	/** Seconds since the season last asked for particles; the pass keeps running while the last ones live out. */
	float particleIdleTime = 1000.0f;
	RE::NiPoint3 lastParticleCamera;
	bool hasParticleCamera = false;
	ParticleDebug particleDebug;

	/** Main thread: tree base form -> drops no autumn leaves (evergreen or leafless), apart from the render thread's evergreenTrees. */
	/** Tree base form -> bit 0 conifer, bit 1 leafless (dead, burnt, stump). Main-update thread only. */
	ankerl::unordered_dense::map<RE::FormID, std::uint8_t> scanEvergreenTrees;
	float treeScanTimer = 0.0f;
	std::mutex treeGridMutex;
	TreeGridData pendingTreeGrid;
	uint32_t pendingTreeGridVersion = 0;
	/** Render thread copy. */
	TreeGridData treeGrid;
	uint32_t treeGridVersion = 0;
};
