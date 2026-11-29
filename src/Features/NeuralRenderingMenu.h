#pragma once

/**
 * @brief Menu page for DLSS Neural Rendering.
 *
 * The pass itself and its settings belong to Upscaling (it runs on the render-resolution scene just before the
 * upscaler, and its settings stay in Upscaling's JSON); this feature only gives it its own page in the menu.
 */
struct NeuralRenderingMenu : Feature
{
	virtual inline std::string GetName() override { return "Neural Rendering"; }
	virtual std::string GetDisplayName() override { return T("feature.neural_rendering.name", "DLSS Neural Rendering"); }
	virtual inline std::string GetShortName() override { return "NeuralRendering"; }
	virtual inline bool IsCore() const override { return false; }
	virtual inline std::string_view GetCategory() const override { return FeatureCategories::kDisplay; }
	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.neural_rendering.description", "NVIDIA DLSS 5 neural rendering of the scene, run before the upscaler. Needs DLSS active and NVIDIA's nvngx_dlssnr.dll, which the player provides."),
			{ T("feature.neural_rendering.key_feature_1", "Settings are shared with Upscaling and saved with it"),
				T("feature.neural_rendering.key_feature_2", "Requires a GPU and runtime build that create NGX feature 18") } };
	}

	/** @brief Draws Upscaling's Neural Rendering settings. */
	virtual void DrawSettings() override;
	virtual void LoadSettings(json&) override {}
	virtual void SaveSettings(json&) override {}
	virtual void RestoreDefaultSettings() override;
};
