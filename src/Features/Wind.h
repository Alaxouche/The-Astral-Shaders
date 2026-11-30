#pragma once

#include "Feature.h"
#include "Features/Wind/GrassWindState.h"
#include "Features/Wind/TransientWindImpulse.h"
#include "Features/Wind/TreeWindState.h"
#include "Features/Wind/WindEffects/WindEffect.h"
#include "Features/Wind/WindField.h"
#include "Features/Wind/WindSettings.h"
#include "Features/Wind/WindTreeBounds.h"

#include <array>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <vector>

/**
 * @brief Wind (ported from Open Shaders): a travelling procedural gust field driven by the weather's wind,
 * transient gusts from shouts, spells, dragons, heavy impacts, explosions and Storm Call strikes, and GPU
 * springs that make grass and loaded trees bend with both.
 *
 * The gust field is evaluated on the CPU for sampling (Tree Wind, Fur Shells) and on the GPU by
 * GrassWindSpringCS and TreeWindSpringCS, which advance rings of spring textures around the player once
 * per frame. RunGrass samples the grass rings at each instance root (VS b3, t105-t110, s14) and falls back
 * to Skyrim's own grass wind outside them. Lighting and Utility bend trees from the tree rings (VS b8,
 * t111-t116, t121-t126, s14) with per-draw tree data in PerShader (VS b4), so shadows and depth follow.
 */
struct Wind : Feature
{
	/** @brief Wind components sampled from an immutable published simulation state. */
	struct PublishedWindSample
	{
		float3 baseVelocity{};
		float3 gustVelocity{};
		float3 transientVelocity{};
		float3 finalVelocity{};
		float3 windExcludingHavokImpulses{};
		float ambientGust{};
		float transientIntensity{};
		uint64_t frameId{};
	};

	/** @brief Which producer owns a transient source, so it can clear only its own. */
	enum class TransientWindSourceOwner : uint8_t
	{
		Generic,
		FusRoDah,
		SpellShout,
		StormCall,
		Explosion,
		Dragon,
		HeavyImpact
	};

	/** @brief Marks whether a transient's triggering event already applies native Havok force. */
	enum class TransientWindPhysics : uint8_t
	{
		Wind,
		Native
	};

	/** @brief Controls which sources survive when the shared pool reaches capacity. */
	enum class TransientWindSourcePriority : uint8_t
	{
		Wingbeat = 10,
		Flight = 20,
		Impact = 40,
		Breath = 50,
		FusRoDah = 60
	};

	Wind();

	virtual inline std::string GetName() override { return "Wind"; }
	virtual std::string GetDisplayName() override { return T("feature.wind.name", "Wind"); }
	virtual inline std::string GetShortName() override { return "Wind"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kGrassAndFoliage; }
	virtual inline std::string_view GetShaderDefineName() override { return "WIND"; }
	virtual inline bool HasShaderDefine(RE::BSShader::Type a_type) override
	{
		return a_type == RE::BSShader::Type::Grass || a_type == RE::BSShader::Type::Lighting || a_type == RE::BSShader::Type::Utility;
	}

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.wind.description", "A travelling gust field driven by the weather's wind, with grass that bends and springs back as gusts pass and reacts to shouts, spells and explosions."),
			{ T("feature.wind.key_feature_1", "Procedural gusts that sweep across the landscape"),
				T("feature.wind.key_feature_2", "Grass bends, rebounds and flutters with the local wind"),
				T("feature.wind.key_feature_3", "Shouts, storm spells, explosions and Storm Call strikes push the grass"),
				T("feature.wind.key_feature_4", "Tree LOD and fur follow the same wind") } };
	}

	using Settings = WindSettings;
	Settings settings;

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;
	virtual void DataLoaded() override;
	/** @brief Drops every transient source: they belong to the scene being left. */
	virtual void GameReset() override;
	/** @brief Advances the gust field and transient sources and publishes them for this frame (render thread, at Present). */
	virtual void Reset() override;

	/**
	 * @brief Advances the spring rings on the first grass draw of a frame and binds them for the grass vertex shader.
	 * @note Called from BSGrassShader::SetupGeometry for every grass pass, native or optimized.
	 */
	void UpdateGrassWindSpring();

	/**
	 * @brief Writes the bend data of the tree drawn by this pass into PerShader, or clears it, and binds the tree rings.
	 * @note Called from BSLightingShader and BSUtilityShader SetupGeometry for every pass.
	 */
	void SetupTreeDraw(const RE::BSRenderPass* a_pass, RE::BSShader::Type a_type);

	/** @brief Samples a position batch from one published render-thread state. */
	[[nodiscard]] bool SamplePublishedWind(std::span<const float3> a_worldPositions,
		std::span<PublishedWindSample> a_samples) const noexcept;
	/**
	 * @brief Reads the published ambient wind: planar unit direction and speed, before gusts and impulses.
	 * @return false until the first wind state has been published.
	 */
	[[nodiscard]] bool GetPublishedAmbientWind(float2& o_direction, float& o_speed) const noexcept;

	/** @brief Adds a one-shot transient source; when the pool is full the least important pending source is dropped. */
	void QueueTransientWindSource(const WindField::TransientWindSource& a_source,
		TransientWindSourceOwner a_owner, TransientWindSourcePriority a_priority,
		TransientWindPhysics a_physics = TransientWindPhysics::Wind);
	/** @brief Removes active and pending sources owned by one producer. */
	void ClearTransientWindSources(TransientWindSourceOwner a_owner);
	/** @brief Unlike ClearTransientWindSources, clears every owner's sources, not just one. */
	void ClearTransientWindImpulses();
	/** @brief Lets the effect routers turn queued game events into sources. Main thread: they read actor 3D. */
	void UpdateWindEffects(float a_frameTime);

private:
	struct RuntimeState
	{
		bool useRealSpeed = true;
		bool useRealDirection = true;
		float overrideSpeed = 1.0f;
		float pendingDirectionDegrees = 0.0f;
		float appliedDirectionDegrees = 0.0f;
	};

	struct ManagedTransientWindSource
	{
		WindField::TransientWindSource source;
		TransientWindSourceOwner owner;
		TransientWindSourcePriority priority;
		uint64_t sequence;
		TransientWindPhysics physics;
	};

	struct PublishedWindState
	{
		WindField::WindTuning tuning{};
		WindField::Field current{};
		WindField::Field transition{};
		float transitionBlend{ 1.0f };
		std::array<WindField::TransientWindSource, WindField::kTransientImpulseCapacity> transients{};
		std::array<TransientWindPhysics, WindField::kTransientImpulseCapacity> transientPhysics{};
		uint32_t transientCount{};
		uint64_t frameId{};
		bool valid{};
	};

	RuntimeState runtimeState;
	GrassWindState grassState;
	TreeWindState treeState;
	uint32_t fieldUploadFrame = UINT32_MAX;

	// Wind effects live until process exit because their Bethesda event sinks remain registered for that lifetime.
	std::vector<std::unique_ptr<WindEffect>> windEffects;

	float windFieldFrameTime = 0.0f;
	float windFieldAdvectionSpeed = 0.0f;
	float windFieldTravelDelta = 0.0f;
	float3 ambientWindVelocity = {};
	WindField::Field windFieldCurrent{};
	WindField::Field windFieldTransition{};
	float windFieldTransitionElapsed = 0.0f;
	float windFieldTransitionBlend = 1.0f;
	bool windFieldTransitionActive = false;
	bool windFieldHasPreviousSample = false;
	WindField::WindTuning windFieldTuning{};

	std::array<WindField::TransientWindSource, WindField::kTransientImpulseCapacity> transientWindImpulses{};
	std::array<TransientWindSourceOwner, WindField::kTransientImpulseCapacity> transientWindImpulseOwners{};
	std::array<TransientWindPhysics, WindField::kTransientImpulseCapacity> transientWindImpulsePhysics{};
	uint32_t activeTransientWindImpulseCount = 0;
	std::vector<ManagedTransientWindSource> activeTransientWindSources;
	std::vector<ManagedTransientWindSource> pendingTransientWindSources;
	uint64_t transientWindSourceSequence = 0;
	mutable std::mutex transientWindImpulseMutex;

	mutable std::shared_mutex publishedWindMutex;
	PublishedWindState publishedWindState{};

	void UpdateWeatherWind();
	void UpdateWindField(const float3& a_direction, float a_speed, float a_frameTime);
	void UpdateTransientWindImpulses(float a_frameTime);
	void PublishWindState() noexcept;
	[[nodiscard]] WindField::WindSample SampleWind(const float3& a_worldPosition) const noexcept;
	[[nodiscard]] uint32_t GetTransientFieldMask() const;
	[[nodiscard]] WindFieldGPUData GetFieldGPUData() const;
	/** @brief Uploads the field constant buffer once per frame, for whichever spring update runs first. */
	void UploadFieldData();
	/** @brief Mean ambient wind velocity, blended through a direction change. */
	[[nodiscard]] float2 GetBlendedAmbientWind() const;

	static void SanitizeSettings(Settings& a_settings);
	static void SanitizeGrassWindSettings(Settings& a_settings);
	static uint32_t SanitizeGrassWindSpringTextureSize(uint32_t a_textureSize);
	void ResetGrassWindSettings();
	void RecreateGrassWindSpringTextures(uint32_t a_qualityIndex, uint32_t a_textureSize);
	void AdvanceGrassWindSpring(ID3D11DeviceContext* a_context);
	void InstallTreeHooks();
	void SetupTreeWindResources();
	void RecreateTreeWindSpringTextures(uint32_t a_qualityIndex);
	void AdvanceTreeWindSpring(ID3D11DeviceContext* a_context, uint32_t a_frame);
	void UpdateTreeWindSpring();

	void DrawWindFieldSettings();
	void DrawWindEffectsSettings();
	void DrawTreeSettings();
	void DrawGrassTransientSettings();
	void DrawGrassWindSettings();
};
