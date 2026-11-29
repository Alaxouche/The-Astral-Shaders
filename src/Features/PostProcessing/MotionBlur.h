#pragma once
// Disable warning about structure padding due to alignment specifier
#pragma warning(disable: 4324)

/**
 * Motion Blur Effect
 *
 * Reconstruction filter after McGuire et al. 2012 and Jimenez (CoD: Advanced Warfare, 2014):
 * 0. Velocity: turns the engine motion vectors into blur vectors in output pixels, choosing camera,
 *    object or combined motion, restricting the blur axes and clamping the blur length
 * 1. Tile max: horizontal pass to [tiles x height], then vertical to [tiles x tiles], with square
 *    tiles as wide as the longest blur so a 3x3 neighbourhood covers every pixel that can reach
 * 2. Neighbor max: dominant velocity of each tile's 3x3 neighbourhood
 * 3. Blur: depth-aware scatter-as-gather along the neighbourhood and the pixel's own direction
 *
 * Runs in the tonemap-time Post Processing chain, after TAA and the upscaler, on the output
 * resolution image; the render-resolution motion vectors are remapped to it.
 */

#include "../../Buffer.h"
#include "PostProcessFeature.h"
#include <EASTL/unique_ptr.h>

struct MotionBlur : public PostProcessFeature
{
	// Feature interface
	inline std::string GetType() const override { return "Motion Blur"; }
	inline std::string GetDisplayName() const override { return T("feature.post_processing.motion_blur.name", "Motion Blur"); }
	inline std::string GetDesc() const override
	{
		return T("feature.post_processing.motion_blur.description", "Creates cinematic motion blur based on camera and object movement.");
	}
	virtual inline bool DisableInMainLoadingMenu() const override { return true; }

	// Constants
	/** Output width the blur lengths are calibrated against; other widths scale them so the blur covers the same share of the screen. */
	static constexpr float ReferenceWidth = 1920.0f;
	static constexpr float MinBlurRadius = 8.0f;
	static constexpr float MaxBlurRadiusLimit = 64.0f;
	/** Linearised depth below which a pixel belongs to the first-person model (same bound as Light Limit Fix's contact shadows). */
	static constexpr float FirstPersonMaxDepth = 16.5f;
	/** Residual object motion, in output pixels per frame, treated as reconstruction noise in Objects Only mode. */
	static constexpr float ObjectMotionDeadZone = 1.0f;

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

	// Settings
	struct Settings
	{
		float VelocityScale = 300.0f;  // Will be mapped from MotionScale
		int SampleCount = 8;           // Doubled internally before sending to shader
		MotionScale ScalePreset = MotionScale::VeryLong;
		float Strength = 1.0f;        // Multiplier on the preset's blur length
		float MaxBlurRadius = 40.0f;  // Longest blur, in pixels at ReferenceWidth
		MotionSource Source = MotionSource::CameraAndObjects;
		BlurAxes Axes = BlurAxes::Both;
		CameraFilter Cameras = CameraFilter::Both;
		FirstPersonModel FirstPerson = FirstPersonModel::OwnMotion;
	};
	Settings settings;

	// Function to map MotionScale enum to actual velocity scale value
	float GetScaleValueFromPreset(MotionScale preset) const
	{
		switch (preset) {
		case MotionScale::VeryShort:
			return 100.0f;
		case MotionScale::Short:
			return 200.0f;
		case MotionScale::Medium:
			return 300.0f;
		case MotionScale::Long:
			return 400.0f;
		case MotionScale::VeryLong:
			return 500.0f;
		default:
			return 300.0f;
		}
	}

	// D3D Resources
	winrt::com_ptr<ID3D11SamplerState> linearSampler;

	// Compute shaders
	winrt::com_ptr<ID3D11ComputeShader> velocityPassShader;     // Pass 0
	winrt::com_ptr<ID3D11ComputeShader> horizontalPassShader;   // Pass 1a
	winrt::com_ptr<ID3D11ComputeShader> verticalPassShader;     // Pass 1b
	winrt::com_ptr<ID3D11ComputeShader> neighborMaxPassShader;  // Pass 2
	winrt::com_ptr<ID3D11ComputeShader> blurPassShader;         // Pass 3

	eastl::unique_ptr<ConstantBuffer> constantBuffer;

	// Textures
	eastl::unique_ptr<Texture2D> velocityTexture;        // Full resolution blur vectors (pixels)
	eastl::unique_ptr<Texture2D> horizontalPassTexture;  // [tiles x height]
	eastl::unique_ptr<Texture2D> verticalPassTexture;    // [tiles x tiles]
	eastl::unique_ptr<Texture2D> neighborMaxTexture;     // [tiles x tiles]
	eastl::unique_ptr<Texture2D> blurOutputTexture;      // Full resolution

	// Dimensions tracking
	uint32_t lastWidth = 0;
	uint32_t lastHeight = 0;
	DXGI_FORMAT lastFormat = DXGI_FORMAT_UNKNOWN;
	uint32_t tileSize = 0;  // Square tile edge in pixels
	uint32_t tileCountX = 0;
	uint32_t tileCountY = 0;
	uint32_t dynamicWidth = 0;   // Dynamic resolution width for dispatch (not for resource sizing)
	uint32_t dynamicHeight = 0;  // Dynamic resolution height for dispatch (not for resource sizing)

	/** Shared by every pass; layout matches motionblur_common.hlsli. */
	struct alignas(16) MotionBlurConstantBuffer
	{
		float4x4 ClipToPrevClip;  // Current clip -> previous clip for a static point (row-vector convention)
		float4 Resolution;        // xy: target texture size, zw: active (dynamic resolution) size
		float4 VelocityParams;    // x: motion pixels -> blur pixels, yz: motion-vector source/display scale, w: max blur radius (pixels)
		float4 Params;            // x: object motion dead zone (pixels), y: first-person max linear depth
		uint32_t Modes[4];        // x: motion source, y: blur axes, z: first-person model, w: tile size (pixels)
		uint32_t Tiles[4];        // xy: tile count, z: sample count
	};
	static_assert(sizeof(MotionBlurConstantBuffer) % 16 == 0);

	MotionBlurConstantBuffer motionBlurCB = {};

	// Interface methods
	void SetupResources() override;
	void ClearShaderCache() override;
	void RestoreDefaultSettings() override;
	void LoadSettings(json&) override;
	void SaveSettings(json&) override;
	void DrawSettings() override;
	void Draw(TextureInfo&) override;

	// Helper methods
	void CompileComputeShaders();
	/** @brief Whether the player's current camera view is one the effect is set to run in. */
	bool IsCameraViewAllowed() const;
	/** @brief Tile edge in pixels for an output of the given width: the longest blur, rounded up. */
	uint32_t ComputeTileSize(uint32_t width) const;
	bool CheckAndResizeResources(const TextureInfo& inout_tex);
	bool UpdateConstantBuffer();
	void SetupComputePass(ID3D11ComputeShader* shader,
		ID3D11ShaderResourceView** srvs,
		uint32_t srvCount,
		ID3D11UnorderedAccessView* uav);
	void ClearComputeResources(uint32_t srvCount = 1);
	void ExecuteVelocityPass();
	void ExecuteHorizontalPass();
	void ExecuteVerticalPass();
	void ExecuteNeighborMaxPass();
	void ExecuteBlurPass(TextureInfo& inout_tex);
};
