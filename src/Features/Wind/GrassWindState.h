#pragma once

#include "Buffer.h"
#include "Features/Wind/TransientWindImpulse.h"
#include "Features/Wind/WindField.h"
#include "Features/Wind/WindSettings.h"
#include "Utils/LazyShader.h"

#include <array>
#include <cstddef>
#include <memory>

/** @brief One spring ring, mirrored by GrassWindSpring::FieldData in Wind/GrassWindSpring.hlsli. */
struct alignas(16) GrassWindSpringFieldData
{
	float2 fieldMinimum;
	float2 previousFieldMinimum;
	float fieldHeight;
	float frameTime;
	float responseRadians;
	float maximumTiltRadians;
	float sensitivity;
	float springFrequency;
	float springDamping;
	uint32_t initialize;
	uint32_t fieldAvailable;
	float fieldSize;
	uint32_t textureSize;
	float maxDistance;
};

STATIC_ASSERT_ALIGNAS_16(GrassWindSpringFieldData);
static_assert(sizeof(GrassWindSpringFieldData) == 64);

/**
 * @brief The spring constant buffer: compute b0 while the rings update, RunGrass VS b3 while grass draws.
 * @details Mirrored by cbuffer SpringField in Wind/GrassWindSpring.hlsli; the members after
 *          transientFlutterHalfLife carry the grass vertex shader's switches.
 */
struct alignas(16) GrassWindSpringData
{
	std::array<GrassWindSpringFieldData, WindSettingsLimits::kGrassWindSpringQualityRangeCount> fields;
	uint32_t activeField;
	uint32_t transientFieldMask;
	float flutterFrequency;
	float transientFlutterStrength;
	float3 flutterAmplitudeResponse;
	float transientFlutterFrequency;
	float flutterGustInfluence;
	float flutterWaveScale;
	float transientResponseRadians;
	float transientFlutterHalfLife;
	uint32_t enableAmbientGrassWind;
	uint32_t enableSpringBend;
	float compressionToBend;
	float flutterStrength;
	uint32_t overrideWindIntensity;
	float windIntensityOverride;
	float2 padding;
};

STATIC_ASSERT_ALIGNAS_16(GrassWindSpringData);
static_assert(sizeof(GrassWindSpringData) == 272);
static_assert(offsetof(GrassWindSpringData, transientFieldMask) == 196);
static_assert(offsetof(GrassWindSpringData, flutterAmplitudeResponse) == 208);
static_assert(offsetof(GrassWindSpringData, flutterGustInfluence) == 224);
static_assert(offsetof(GrassWindSpringData, transientFlutterHalfLife) == 236);
static_assert(offsetof(GrassWindSpringData, enableAmbientGrassWind) == 240);
static_assert(offsetof(GrassWindSpringData, overrideWindIntensity) == 256);

/** @brief The wind field for the spring compute shader (b1), mirrored by cbuffer WindFieldData in Wind/WindField.hlsli. */
struct alignas(16) WindFieldGPUData
{
	WindField::WindTuning tuning;
	WindField::Field current;
	WindField::Field transition;
	/** x current/transition blend, y unused, z gust advection speed, w timer in seconds. */
	float4 transitionData;
	std::array<uint32_t, 4> activeCounts;
	std::array<WindField::TransientWindSource, WindField::kTransientImpulseCapacity> transients;
};

STATIC_ASSERT_ALIGNAS_16(WindFieldGPUData);
static_assert(offsetof(WindFieldGPUData, current) == 80);
static_assert(offsetof(WindFieldGPUData, transitionData) == 144);
static_assert(offsetof(WindFieldGPUData, transients) == 176);
static_assert(sizeof(WindFieldGPUData) == 176 + 80 * WindField::kTransientImpulseCapacity);

/** @brief GPU resources and history of the grass spring rings. */
struct GrassWindState
{
	using TexturePair = std::array<std::unique_ptr<Texture2D>, 2>;

	std::unique_ptr<ConstantBuffer> springConstantBuffer;
	std::unique_ptr<ConstantBuffer> fieldConstantBuffer;
	std::array<TexturePair, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springResponseTextures;
	std::array<TexturePair, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springVelocityTextures;
	winrt::com_ptr<ID3D11SamplerState> springSampler;
	std::array<uint32_t, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springTextureIndices{};
	std::array<uint32_t, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springTextureSizes{};
	std::array<float, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springWorldSizes{};
	std::array<float2, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springFieldMinimum{};
	std::array<float2, WindSettingsLimits::kGrassWindSpringQualityRangeCount> previousSpringFieldMinimum{};
	std::array<bool, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springInitialized{};
	std::array<bool, WindSettingsLimits::kGrassWindSpringQualityRangeCount> springFieldAvailable{};
	Util::LazyShader<ID3D11ComputeShader> springComputeShader;
	/** @brief Frame the rings were last advanced on; the first grass draw of a frame runs the update. */
	uint32_t lastUpdateFrame = UINT32_MAX;
};
