#pragma once

#include "Buffer.h"
#include "Utils/LazyShader.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

// These dimensions mirror the field and transient-height counts in Wind/TreeWindSpring.hlsli.
inline constexpr uint32_t kTreeWindSpringFieldCount = 3;
inline constexpr uint32_t kTreeWindTransientHeightCount = 3;
inline constexpr std::array<uint32_t, kTreeWindSpringFieldCount> kTreeWindSpringTextureSizes{ 256, 128, 128 };
inline constexpr std::array<float, kTreeWindSpringFieldCount> kTreeWindSpringMaximumDistances{ 8000.0f, 20000.0f, 60000.0f };

/** @brief One tree ring, mirrored by TreeWindSpring::FieldData. */
struct alignas(16) TreeWindSpringFieldData
{
	float2 fieldMinimum;
	float2 previousFieldMinimum;
	float fieldHeight;
	float frameTime;
	float fieldSize;
	uint32_t textureSize;
	uint32_t initialize;
	uint32_t fieldAvailable;
	float maxDistance;
	float previousFieldHeight;
};

STATIC_ASSERT_ALIGNAS_16(TreeWindSpringFieldData);
static_assert(sizeof(TreeWindSpringFieldData) == 48);

/**
 * @brief The tree spring constant buffer: compute b0 while the rings update, Lighting/Utility VS b8 while trees draw.
 * @details Mirrored by cbuffer SpringField in Wind/TreeWindSpring.hlsli.
 */
struct alignas(16) TreeWindSpringData
{
	std::array<TreeWindSpringFieldData, kTreeWindSpringFieldCount> fields;
	uint32_t activeField;
	float springFrequency;
	float springDamping;
	float gustScale;
	float gustSoftLimit;
	uint32_t transientFieldMask;
	float transientSpringFrequency;
	float transientSpringDamping;
	uint32_t transientHistoryMask;
	float3 padding;
	/** Mean wind outside the rings: xy current, zw previous frame. */
	float4 ambientWind;
	/** x trunk bend sensitivity, y leaf flutter gain, zw unused. */
	float4 treeResponse;
};

STATIC_ASSERT_ALIGNAS_16(TreeWindSpringData);
static_assert(sizeof(TreeWindSpringData) == 224);
static_assert(offsetof(TreeWindSpringData, activeField) == 144);
static_assert(offsetof(TreeWindSpringData, transientHistoryMask) == 176);
static_assert(offsetof(TreeWindSpringData, ambientWind) == 192);
static_assert(offsetof(TreeWindSpringData, treeResponse) == 208);

/** @brief GPU resources and history of the tree spring rings. */
struct TreeWindState
{
	using TexturePair = std::array<std::unique_ptr<Texture2D>, 2>;

	std::unique_ptr<ConstantBuffer> springConstantBuffer;
	std::array<TexturePair, kTreeWindSpringFieldCount> springResponseTextures;
	std::array<TexturePair, kTreeWindSpringFieldCount> springVelocityTextures;
	// Three array slices cache low, middle and high transient response samples.
	std::array<TexturePair, kTreeWindSpringFieldCount> transientTextures;
	std::array<TexturePair, kTreeWindSpringFieldCount> transientVelocityTextures;
	winrt::com_ptr<ID3D11SamplerState> springSampler;
	std::array<uint32_t, kTreeWindSpringFieldCount> springTextureIndices{};
	std::array<float2, kTreeWindSpringFieldCount> springFieldMinimum{};
	std::array<float2, kTreeWindSpringFieldCount> previousSpringFieldMinimum{};
	std::array<float, kTreeWindSpringFieldCount> springFieldHeight{};
	std::array<float, kTreeWindSpringFieldCount> previousSpringFieldHeight{};
	std::array<bool, kTreeWindSpringFieldCount> springInitialized{};
	std::array<bool, kTreeWindSpringFieldCount> springFieldAvailable{};
	uint32_t lastUpdateFrame = 0;
	bool hasUpdated = false;
	uint32_t transientHistoryMask = 0;
	float2 previousAmbientWind{};
	Util::LazyShader<ID3D11ComputeShader> springFieldComputeShader;
	Util::LazyShader<ID3D11ComputeShader> ambientFieldComputeShader;
	/** @brief Tree draws that bent this frame and last frame, for the Debug section. */
	uint32_t bentDrawsThisFrame = 0;
	uint32_t bentDrawsLastFrame = 0;
};
