#pragma once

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
				T("feature.seasons.key_feature_4", "Trees, tree LOD, grass and TruePBR foliage") }
		};
	}

	/** @brief Persisted user settings. */
	struct Settings
	{
		bool Enabled = true;
		bool AffectTrees = true;
		/** @brief Off by default: LOD atlases mix conifers and broadleaves, so a whole distant pine forest would turn. */
		bool AffectTreeLOD = false;
		bool AffectGrass = true;
		/** @brief Strength of each season's change, 0 to 1. */
		float SpringStrength = 0.5f;
		float SummerStrength = 0.5f;
		float AutumnStrength = 1.0f;
		float WinterStrength = 0.75f;
		/** @brief How far apart groves change, in world units (about 70 units per metre). */
		float PatchSize = 2048.0f;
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
	};
	static_assert(sizeof(GPUSettings) == 32);

	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;
	virtual void PostPostLoad() override;
	/** @brief Forgets the tree classification: forms belong to the loaded data. */
	virtual void DataLoaded() override { evergreenTrees.clear(); }

	/**
	 * @brief Flags the Lighting pass's tree as evergreen (pine, fir, spruce...) in ExtraShaderDescriptor, or clears the flag.
	 * @param a_pass The Lighting pass about to be set up.
	 */
	void UpdatePermutation(RE::BSRenderPass* a_pass);

	/** @brief Season amounts for this frame, cheap enough for every shared-data upload. */
	GPUSettings GetCommonBufferData();

private:
	/** @brief The calendar month as 0 (start of Morning Star) to 12; -1 without a calendar. */
	static float GetMonth();
	/** @brief Raw season curves (spring, dryness, autumn, winter) for a month, before strengths. */
	static float4 GetCurves(float a_month);

	// Debug only, not saved: a month to show instead of the calendar's (-1 = calendar).
	float debugMonth = -1.0f;
	/** Tree base form -> evergreen, from its model path. Render thread only. */
	ankerl::unordered_dense::map<RE::FormID, bool> evergreenTrees;
	/** @brief Whether a tree model path names a conifer. */
	static bool IsEvergreenModel(std::string_view a_model);
};
