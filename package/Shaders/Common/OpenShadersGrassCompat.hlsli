#ifndef __OPEN_SHADERS_GRASS_COMPAT_DEPENDENCY_HLSL__
#define __OPEN_SHADERS_GRASS_COMPAT_DEPENDENCY_HLSL__

// Maps the Open Shaders API called by RunGrass.hlsl's pixel shaders onto this fork.
//
// Open Shaders passes a VR eye index to its screen and water helpers and colour-manages through its
// own pipeline (CS Utility adjustments, a runtime Linear Lighting switch). This fork is flat-screen and
// colour-manages through ColorManagement.hlsli, so each helper here forwards to the fork's equivalent
// and drops the eye index. Included after the feature headers, from the pixel half only.

#include "Common/ColorManagement.hlsli"
#include "Common/LightDisk.hlsli"

namespace MotionBlur
{
	float2 GetSSMotionVector(float4 a_wsPosition, float4 a_previousWSPosition, uint a_eyeIndex)
	{
		return GetSSMotionVector(a_wsPosition, a_previousWSPosition);
	}
}

namespace FrameBuffer
{
	float2 ViewToUV(float3 x, bool is_position, uint a_eyeIndex)
	{
		return ViewToUV(x, is_position);
	}

	float3 WorldToView(float3 x, bool is_position, uint a_eyeIndex)
	{
		return WorldToView(x, is_position);
	}

	float3 ViewToWorld(float3 x, bool is_position, uint a_eyeIndex)
	{
		return ViewToWorld(x, is_position);
	}
}

namespace SharedData
{
	float4 GetWaterData(float3 worldPosition, uint a_eyeIndex)
	{
		return GetWaterData(worldPosition);
	}
}

#if defined(SCREEN_SPACE_SHADOWS)
namespace ScreenSpaceShadows
{
	float GetScreenSpaceShadow(float3 screenPosition, float2 uv, float noise, uint a_eyeIndex)
	{
		return GetScreenSpaceShadow(screenPosition, uv, noise);
	}
}
#endif

namespace Color
{
	/** @brief Diffuse texture colour into the lighting space: the fork's Albedo(DiffuseToWorking), linear input under TRUE_PBR. */
	float3 Diffuse(float3 color)
	{
#if defined(TRUE_PBR)
		return Albedo(ColorManagement::DiffuseToWorking(color, true));
#else
		return Albedo(ColorManagement::DiffuseToWorking(color));
#endif
	}

	/**
	 * @brief Authored (vertex) colour into the space it is multiplied in.
	 *
	 * TRUE_PBR multiplies it into the PBR material colour, so it is decoded to linear and re-encoded like the
	 * material; the vanilla paths take it in the working space.
	 */
	float3 AuthoredColor(float3 color)
	{
#if defined(TRUE_PBR)
		return LinearToPBRMaterial(LinearSRGBToWorking(ColorManagement::PBRVertexColorToLinear(color)));
#else
		return ColorManagement::SRGBToWorking(color);
#endif
	}

	/** @brief Linear sRGB-gamut colour into the working gamut. */
	float3 GamutTransform(float3 linearColor)
	{
		return LinearSRGBToWorking(linearColor);
	}

	/** @brief Scale of the vanilla lighting lobes against Lambert diffuse: 1/pi under Linear Lighting, as BRDFScale. */
	float VanillaNormalization()
	{
		return BRDFScale;
	}
}

#if defined(SNOW_COVER)
namespace SnowCover
{
	bool IsActive()
	{
		return SharedData::snowCoverSettings.EnableSnowCover;
	}

	/**
	 * @brief Open Shaders' grass snow entry point on this fork's Snow Cover foliage snow.
	 *
	 * Sky visibility drives the occlusion as the fork's grass did; Expensive Foliage also hides snow under
	 * the texel above (the blade covering this one), and snow stops at the water line.
	 */
	void ApplyGrassSnow(inout float3 color, float3 normal, float3 relativeWorldPos, float2 uv, float3 viewPosition, float skyVisibility, bool complex, uint eyeIndex, Texture2D<float4> diffuseTexture)
	{
		float snowOcclusion = smoothstep(0, 0.75, skyVisibility) * 0.55;
		if (SharedData::snowCoverSettings.EnableExpensiveFoliage) {
			float rx;
			float ry;
			diffuseTexture.GetDimensions(rx, ry);
			const float2 coveringUV = complex ? float2(uv.x, uv.y * 0.5 - 0.5 / ry) : uv - float2(0, 1.0 / ry);
			snowOcclusion = max(snowOcclusion, 1 - diffuseTexture.SampleBias(SampBaseSampler, coveringUV, SharedData::MipBias).a);
		}
		snowOcclusion *= saturate(relativeWorldPos.z - SharedData::GetWaterData(relativeWorldPos).w);
		ApplySnowFoliage(color, float3(uv, normal.z * 0.5 + 0.5), relativeWorldPos + FrameBuffer::CameraPosAdjust.xyz, snowOcclusion, length(viewPosition), 1.0);
	}
}
#endif

#endif  // __OPEN_SHADERS_GRASS_COMPAT_DEPENDENCY_HLSL__
