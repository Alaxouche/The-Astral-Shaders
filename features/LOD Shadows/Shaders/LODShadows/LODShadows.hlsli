#ifndef LOD_SHADOWS_HLSLI
#define LOD_SHADOWS_HLSLI

// LOD Shadows, ported from Open Shaders: cached directional depth from LOD terrain, distant objects, LOD trees
// and loaded statics, in three nested maps. The receiver mask compute pass (FilterMask.cs.hlsl) shades every
// deferred pixel from the scene depth; the deferred Lighting pass reads that mask and falls back to the maps
// where the mask does not match its depth (distant LOD terrain, whose depth is offset).
// Pixel shaders read the map data from the feature buffer (SharedData::lodShadowsData), compute passes from a
// structured buffer, so pixel shaders need only two texture slots: t114 depth maps, t116 receiver mask.

#include "Common/FrameBuffer.hlsli"
#include "Common/SharedData.hlsli"

namespace LODShadows
{
	static const uint MapCount = 3;
	static const uint DepthSliceCount = MapCount * 3;
	static const float BorderWidth = 0.05;
	static const float MinReceiverPlaneCosine = 1e-4;
	static const float MinReceiverPlaneDepth = 1e-20;
	static const float MinMaskWeight = 1e-6;
	static const float MaskDepthSensitivity = 128.0;
	static const float MinMaskDepth = 1.0;
	// Fraction of the native shadow distance where loaded objects start to cast from the cached maps.
	static const float NativeFadeStartFraction = 0.8;
	// Clip depth where the distant terrain depth offset starts (LodLandscape::AdjustLodLandscapeVertexPositionCS).
	static const float LodLandscapeDepthBiasStart = 70000.0;

#if defined(PSHADER)
	Texture2DArray<float> DepthMaps : register(t114);
	Texture2D<float4> FilteredMask : register(t116);
#	define LOD_SHADOW_MAP(i) SharedData::lodShadowsData.Maps[i]
#else
	Texture2DArray<float> DepthMaps : register(t117);
	StructuredBuffer<SharedData::LODShadowMapData> Maps : register(t118);
#	define LOD_SHADOW_MAP(i) Maps[i]
#endif

	bool ReplacesTerrainShadows()
	{
		return LOD_SHADOW_MAP(1).parameters.w > 0.0;
	}

	float GetObjectShadowWeight(float3 position)
	{
		float endDistance = LOD_SHADOW_MAP(2).parameters.w;
		float depth = mul(FrameBuffer::CameraView, float4(position, 1)).z;
		return endDistance > 0.0 ? smoothstep(endDistance * NativeFadeStartFraction, endDistance, depth) : 1.0;
	}

	float MaskDepthWeight(float depth, float sampleDepth)
	{
		return exp2(-abs(depth - sampleDepth) * MaskDepthSensitivity);
	}

	float CompareBilinear(float2 uv, float2 offset, float slice, float depth, float2 depthGradient, float texelSize, SamplerState linearSampler)
	{
		float2 sampleUV = uv + offset;
		float4 depths = DepthMaps.GatherRed(linearSampler, float3(sampleUV, slice));
		float2 fraction = frac(sampleUV / texelSize - 0.5);
		float2 baseOffset = offset - fraction * texelSize;
		float4 receiverDepths = depth + dot(depthGradient, baseOffset) +
		                        float4(depthGradient.y, depthGradient.x + depthGradient.y, depthGradient.x, 0.0) * texelSize;
		float4 lit = step(receiverDepths, depths);
		return lerp(lerp(lit.w, lit.z, fraction.x), lerp(lit.x, lit.y, fraction.x), fraction.y);
	}

	float2 SampleMap(float3 worldPosition, float3 positionDx, float3 positionDy, float4x4 worldToClip,
		float slice, float bias, float texelSize, SamplerState linearSampler, out float coverage, bool sampleDistant)
	{
		float3 clipPosition = mul(float4(worldPosition, 1), worldToClip).xyz;
		float2 uv = clipPosition.xy * float2(0.5, -0.5) + 0.5;
		float edge = min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y));
		coverage = 0.0;
		float2 visibility = 1.0;
		[branch] if (edge > 0 && clipPosition.z > 0 && clipPosition.z < 1)
		{
			float3 shadowDx = mul(float4(positionDx, 0), worldToClip).xyz * float3(0.5, -0.5, 1.0);
			float3 shadowDy = mul(float4(positionDy, 0), worldToClip).xyz * float3(0.5, -0.5, 1.0);
			float3 receiverPlane = cross(shadowDx, shadowDy);
			float2 depthGradient = 0.0;
			[branch] if (abs(receiverPlane.z) > MinReceiverPlaneCosine * length(receiverPlane))
				depthGradient = -receiverPlane.xy * sign(receiverPlane.z) / max(abs(receiverPlane.z), MinReceiverPlaneDepth);
			coverage = saturate(edge / BorderWidth);
			visibility = CompareBilinear(uv, 0.0, slice, clipPosition.z - bias, depthGradient, texelSize, linearSampler);
			// The second half of the array holds each map before loaded objects were drawn into it.
			[branch] if (sampleDistant)
				visibility.y = CompareBilinear(uv, 0.0, slice + DepthSliceCount, clipPosition.z - bias, depthGradient, texelSize, linearSampler);
		}
		return visibility;
	}

	float2 SampleMapHistory(float3 worldPosition, float3 positionDx, float3 positionDy, SharedData::LODShadowMapData map,
		SamplerState linearSampler, out float coverage, bool sampleDistant)
	{
		float2 visibility = SampleMap(worldPosition, positionDx, positionDy, map.worldToClip,
			map.parameters.x, map.parameters.z, map.filter.x, linearSampler, coverage, sampleDistant);
		// A rebuilt map fades in over the one it replaces.
		[branch] if (map.history.z > 0.0 && map.history.y < 1.0)
		{
			float previousCoverage;
			float2 previousVisibility = SampleMap(worldPosition, positionDx, positionDy, map.historyWorldToClip,
				map.history.x, map.filter.z, map.filter.x, linearSampler, previousCoverage, sampleDistant);
			float2 occlusion = lerp((1.0 - previousVisibility) * previousCoverage, (1.0 - visibility) * coverage, map.history.y);
			coverage = lerp(previousCoverage, coverage, map.history.y);
			visibility = 1.0 - occlusion / max(coverage, MinMaskWeight);
		}
		return visibility;
	}

	/** Visibility from the nested maps, finest first. objectWeight 0 ignores loaded objects (native shadows cover them). */
	float FilterShadow(float3 worldPosition, float3 positionDx, float3 positionDy,
		SamplerState linearSampler, out float coverage, float objectWeight = 1.0)
	{
		float shadow = 1.0;
		float remaining = 1.0;
		[branch] if (LOD_SHADOW_MAP(0).parameters.w > 0)
		{
			[loop] for (uint i = 0; i < MapCount && remaining > 0.0; ++i)
			{
				SharedData::LODShadowMapData map = LOD_SHADOW_MAP(i);
				[branch] if (map.parameters.y == 0) continue;
				[branch] if (objectWeight == 0.0)
				{
					map.parameters.x += DepthSliceCount;
					map.history.x += DepthSliceCount;
				}
				float mapCoverage;
				bool blendObjects = objectWeight > 0.0 && objectWeight < 1.0;
				float2 visibilityPair = SampleMapHistory(worldPosition, positionDx, positionDy, map, linearSampler, mapCoverage, blendObjects);
				float visibility = blendObjects ? lerp(visibilityPair.y, visibilityPair.x, objectWeight) : visibilityPair.x;
				float occlusion = (1.0 - visibility) * mapCoverage;
				shadow -= occlusion * remaining;
				remaining *= 1.0 - mapCoverage;
			}
		}
		coverage = 1.0 - remaining;
		return shadow;
	}

#if defined(PSHADER)
	/**
	 * Deferred receiver shadow. worldPosition is camera-relative. Reads the filtered receiver mask where its depth
	 * matches this pixel, else samples the maps directly.
	 */
	float GetShadow(float3 worldPosition, float2 screenUV, SamplerState linearSampler, out float coverage)
	{
		coverage = 0.0;
		float visibility = 1.0;
		bool maskValid = false;
		float3 absolutePosition = worldPosition + FrameBuffer::CameraPosAdjust.xyz;
		float3 positionDx = ddx(absolutePosition);
		float3 positionDy = ddy(absolutePosition);
		float objectWeight = GetObjectShadowWeight(worldPosition);
		float4 positionCS = mul(FrameBuffer::CameraViewProj, float4(worldPosition, 1));
		bool matchingDepth = true;
#	if defined(LODLANDSCAPE) || defined(LODLANDNOISE)
		// The distant terrain depth offset must not become a displaced shadow receiver.
		matchingDepth = FrameBuffer::ToStandardClipZ(positionCS) <= LodLandscapeDepthBiasStart;
#	endif
		[branch] if (LOD_SHADOW_MAP(0).filter.w > 0.0 && matchingDepth)
		{
			float2 dimensions = float2(LOD_SHADOW_MAP(1).filter.w, LOD_SHADOW_MAP(2).filter.w);
			float2 pixel = screenUV * dimensions - 0.5;
			int2 base = int2(floor(pixel));
			float2 fraction = frac(pixel);
			float depth = log2(max(MinMaskDepth, mul(FrameBuffer::CameraView, float4(worldPosition, 1)).z));
			int2 upper = int2(dimensions) - 1;
			float3 result = 0.0;
			[unroll] for (int y = 0; y < 2; ++y)
				[unroll] for (int x = 0; x < 2; ++x)
			{
				float4 sample = FilteredMask.Load(int3(clamp(base + int2(x, y), 0, upper), 0));
				float weight = (x ? fraction.x : 1.0 - fraction.x) * (y ? fraction.y : 1.0 - fraction.y) * MaskDepthWeight(depth, sample.z);
				result += float3(sample.xy, 1) * weight;
			}
			if (result.z > MinMaskWeight) {
				coverage = result.y / result.z;
				visibility = result.x / result.z;
				maskValid = true;
			}
		}
		[branch] if (!maskValid)
			visibility = FilterShadow(absolutePosition, positionDx, positionDy, linearSampler, coverage, objectWeight);
		return visibility;
	}
#endif
}
#endif
