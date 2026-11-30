#pragma once
// Disable warning about structure padding due to alignment specifier
#pragma warning(disable: 4324)

/**
 * Motion Blur
 *
 * Reconstruction filter after McGuire et al. 2012 and Jimenez (CoD: Advanced Warfare, 2014):
 * 0. Velocity: turns the engine motion vectors into blur vectors in output pixels, choosing camera,
 *    object or combined motion, restricting the blur axes and clamping the blur length
 * 1. Tile max: horizontal pass to [tiles x height], then vertical to [tiles x tiles], with square
 *    tiles as wide as the longest blur so a 3x3 neighbourhood covers every pixel that can reach
 * 2. Neighbor max: dominant velocity of each tile's 3x3 neighbourhood
 * 3. Blur: depth-aware scatter-as-gather along the neighbourhood and the pixel's own direction
 *
 * Standalone: it blurs the HDR scene in place at the start of the tonemap pass
 * (PostProcessingExtensions::Main_HDRTonemapBlendCinematic_Render), before Post Processing or
 * Effects11 take it over, so it runs whether or not either is loaded. That is after TAA and the
 * upscaler, on the output-resolution image; the render-resolution motion vectors are remapped to it.
 */

#include "Buffer.h"
#include "Feature.h"

#include <EASTL/unique_ptr.h>

struct MotionBlur : Feature
{
	virtual inline std::string GetName() override { return "Motion Blur"; }
	virtual std::string GetDisplayName() override { return T("feature.motion_blur.name", "Motion Blur"); }
	virtual inline std::string GetShortName() override { return "MotionBlur"; }
	virtual std::string_view GetCategory() const override { return FeatureCategories::kPostProcessing; }

	virtual std::pair<std::string, std::vector<std::string>> GetFeatureSummary() override
	{
		return { T("feature.motion_blur.description", "Cinematic motion blur from camera and object movement."),
			{ T("feature.motion_blur.key_feature_1", "Blurs moving characters, creatures and props, the camera, or both"),
				T("feature.motion_blur.key_feature_2", "Depth-aware: moving objects smear over the background, still ones stay sharp"),
				T("feature.motion_blur.key_feature_3", "Works with or without Post Processing and Effects11") } };
	}

	// Constants
	/** Output width the blur lengths are calibrated against; other widths scale them so the blur covers the same share of the screen. */
	static constexpr float ReferenceWidth = 1920.0f;
	static constexpr float MinBlurRadius = 8.0f;
	static constexpr float MaxBlurRadiusLimit = 64.0f;
	/** Linearised depth below which a pixel belongs to the first-person model (same bound as Light Limit Fix's contact shadows). */
	static constexpr float FirstPersonMaxDepth = 16.5f;
	/** Residual object motion, in output pixels per frame, treated as reconstruction noise in Objects Only mode. */
	static constexpr float ObjectMotionDeadZone = 1.0f;
	/** Velocity scale of the Medium preset, the reference the shutter-angle mapping is calibrated to. */
	static constexpr float ReferenceVelocityScale = 300.0f;

	// Motion scale presets
	enum class MotionScale
	{
		VeryShort = 0,
		Short = 1,
		Medium = 2,
		Long = 3,
		VeryLong = 4
	};

	/** Which motion the blur follows. */
	enum class MotionSource
	{
		CameraAndObjects = 0,
		ObjectsOnly = 1,
		CameraOnly = 2
	};

	/** Screen axes the blur may run along. */
	enum class BlurAxes
	{
		Both = 0,
		Horizontal = 1,
		Vertical = 2
	};

	/** Player camera views the effect runs in. */
	enum class CameraFilter
	{
		Both = 0,
		FirstPerson = 1,
		ThirdPerson = 2
	};

	/** How the first-person arms and weapon are blurred. */
	enum class FirstPersonModel
	{
		OwnMotion = 0,
		Sharp = 1
	};

	/** Debug-only output replacing the blurred image. */
	enum class DebugView
	{
		Off = 0,
		BlurVectors = 1,
		TileMax = 2
	};

	struct Settings
	{
		bool Enabled = true;
		MotionScale ScalePreset = MotionScale::VeryLong;
		bool FollowCinematicCamera = true;  // Use Post Processing's Cinematic Camera shutter angle when it is active
		float Strength = 1.0f;              // Multiplier on the preset's blur length
		float MaxBlurRadius = 40.0f;        // Longest blur, in pixels at ReferenceWidth
		int SampleCount = 8;                // Doubled internally before sending to shader
		MotionSource Source = MotionSource::CameraAndObjects;
		BlurAxes Axes = BlurAxes::Both;
		CameraFilter Cameras = CameraFilter::Both;
		FirstPersonModel FirstPerson = FirstPersonModel::OwnMotion;
	};
	Settings settings;

	/** @brief Velocity scale of a Motion Length preset. */
	static float GetScaleValueFromPreset(MotionScale preset);

	virtual void SetupResources() override;
	virtual void ClearShaderCache() override;
	virtual void PostPostLoad() override;
	virtual void Reset() override;
	virtual void DrawSettings() override;
	virtual bool HasDebugSection() const override { return true; }
	virtual void DrawDebugSection() override;
	virtual void LoadSettings(json& o_json) override;
	virtual void SaveSettings(json& o_json) override;
	virtual void RestoreDefaultSettings() override;

	/**
	 * @brief Blurs the HDR scene in place before the tonemap pass reads it.
	 * @param a_input Render target the tonemap hook was handed as its input.
	 */
	void DrawBeforeTonemap(RE::RENDER_TARGET a_input);

	/** Set by the ISRefraction hook: the scene then lives in kMAIN_COPY whatever the tonemap input says. */
	bool refractionRan = false;

	struct BSImagespaceShaderRefraction_SetupTechnique
	{
		static void thunk(RE::BSShader* a_shader, RE::BSShaderMaterial* a_material);
		static inline REL::Relocation<decltype(thunk)> func;
	};

private:
	/** Shared by every pass; layout matches motionblur_common.hlsli. */
	struct alignas(16) MotionBlurConstantBuffer
	{
		float4x4 ClipToPrevClip;  // Current clip -> previous clip for a static point (row-vector convention)
		float4 Resolution;        // xy: target texture size, zw: active (dynamic resolution) size
		float4 VelocityParams;    // x: motion pixels -> blur pixels, yz: motion-vector source/display scale, w: max blur radius (pixels)
		float4 Params;            // x: object motion dead zone (pixels), y: first-person max linear depth, z: scene colour gamma
		uint32_t Modes[4];        // x: motion source, y: blur axes, z: first-person model, w: tile size (pixels)
		uint32_t Tiles[4];        // xy: tile count, z: sample count, w: debug view
	};
	static_assert(sizeof(MotionBlurConstantBuffer) % 16 == 0);

	/** Why the effect did not run this frame, for the Debug section. */
	enum class SkipReason
	{
		None,
		Disabled,
		CameraView,
		Menu,
		NoWorld,
		Shaders,
		Resources
	};

	bool CompileShaders();
	bool IsCameraViewAllowed() const;
	/** @brief Velocity scale from the Motion Length preset, or the Cinematic Camera shutter while it drives it. */
	float GetVelocityScale(float* a_shutterAngle = nullptr) const;
	uint32_t ComputeTileSize(uint32_t width) const;
	bool CheckAndResizeResources(ID3D11Texture2D* a_scene, DXGI_FORMAT a_format);
	bool UpdateConstantBuffer();
	void SetupComputePass(ID3D11ComputeShader* shader, ID3D11ShaderResourceView** srvs, uint32_t srvCount, ID3D11UnorderedAccessView* uav);
	void ClearComputeResources(uint32_t srvCount);
	void ExecutePasses(ID3D11ShaderResourceView* a_sceneSRV, ID3D11ShaderResourceView* a_motionSRV, ID3D11ShaderResourceView* a_depthSRV);

	winrt::com_ptr<ID3D11SamplerState> linearSampler;

	winrt::com_ptr<ID3D11ComputeShader> velocityPassShader;     // Pass 0
	winrt::com_ptr<ID3D11ComputeShader> horizontalPassShader;   // Pass 1a
	winrt::com_ptr<ID3D11ComputeShader> verticalPassShader;     // Pass 1b
	winrt::com_ptr<ID3D11ComputeShader> neighborMaxPassShader;  // Pass 2
	winrt::com_ptr<ID3D11ComputeShader> blurPassShader;         // Pass 3
	bool shaderCompileFailed = false;

	eastl::unique_ptr<ConstantBuffer> constantBuffer;

	eastl::unique_ptr<Texture2D> velocityTexture;        // Full resolution blur vectors (pixels)
	eastl::unique_ptr<Texture2D> horizontalPassTexture;  // [tiles x height]
	eastl::unique_ptr<Texture2D> verticalPassTexture;    // [tiles x tiles]
	eastl::unique_ptr<Texture2D> neighborMaxTexture;     // [tiles x tiles]
	eastl::unique_ptr<Texture2D> blurOutputTexture;      // Full resolution, the scene's format

	uint32_t lastWidth = 0;
	uint32_t lastHeight = 0;
	DXGI_FORMAT lastFormat = DXGI_FORMAT_UNKNOWN;
	uint32_t tileSize = 0;  // Square tile edge in pixels
	uint32_t tileCountX = 0;
	uint32_t tileCountY = 0;
	uint32_t dynamicWidth = 0;   // Dynamic resolution width for dispatch (not for resource sizing)
	uint32_t dynamicHeight = 0;  // Dynamic resolution height for dispatch (not for resource sizing)

	MotionBlurConstantBuffer motionBlurCB = {};

	// Per-frame bookkeeping
	uint32_t lastDrawnFrame = UINT32_MAX;
	SkipReason lastSkip = SkipReason::None;
	RE::RENDER_TARGET lastSceneTarget = RE::RENDER_TARGET::kNONE;
	bool lastUsedWorldCamera = false;
	DebugView debugView = DebugView::Off;
};
