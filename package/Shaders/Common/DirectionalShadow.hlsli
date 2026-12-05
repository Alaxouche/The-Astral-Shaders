#ifndef __DIRECTIONAL_SHADOW_DEPENDENCY_HLSL__
#define __DIRECTIONAL_SHADOW_DEPENDENCY_HLSL__

// Directional shadow lookup with the API of Open Shaders' DirectionalShadow.hlsli, for the ported grass shaders.
// Open Shaders samples Light Limit Fix's own sun cascades here because its engine mask is empty under LLF.
// This fork's engine shadow mask stays valid with every feature, so the scene shadow is that mask.

namespace DirectionalShadow
{
	float GetSceneDirectionalShadow(float3 worldPosition, float3 worldPositionWS, uint eyeIndex, float a_screenNoise, float a_engineMaskShadow, out float directionalCoverage, out float nativeContactWeight)
	{
		directionalCoverage = 1.0;
		nativeContactWeight = 1.0;
		return a_engineMaskShadow;
	}

	float GetSceneDirectionalShadow(float3 worldPosition, float3 worldPositionWS, uint eyeIndex, float a_screenNoise, float a_engineMaskShadow, out float directionalCoverage)
	{
		float nativeContactWeight;
		return GetSceneDirectionalShadow(worldPosition, worldPositionWS, eyeIndex, a_screenNoise, a_engineMaskShadow, directionalCoverage, nativeContactWeight);
	}

	float GetSceneDirectionalShadow(float3 worldPosition, float3 worldPositionWS, uint eyeIndex, float a_screenNoise, float a_engineMaskShadow)
	{
		float directionalCoverage;
		return GetSceneDirectionalShadow(worldPosition, worldPositionWS, eyeIndex, a_screenNoise, a_engineMaskShadow, directionalCoverage);
	}
}

#endif  // __DIRECTIONAL_SHADOW_DEPENDENCY_HLSL__
