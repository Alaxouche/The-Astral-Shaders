#ifndef __EXPONENTIAL_HEIGHT_FOG_VOLUMETRIC_MISTS_HLSLI__
#define __EXPONENTIAL_HEIGHT_FOG_VOLUMETRIC_MISTS_HLSLI__

#include "Common/ValueNoise.hlsli"
#include "ExponentialHeightFog/VolumetricFogCSCommon.hlsli"

namespace ExponentialHeightFog
{
	static const float kMistGridRangeFraction = 0.9f;
	static const float kMistRangeFadeStart = 0.5f;
	static const float kMistWeatherReferenceDistance = 8192.0f;
	static const float kMistMaxReferenceOpticalDepth = 0.75f;
	static const float kMistPocketOpticalDepthScale = 3.0f;
	static const float2 kMistResolutionFade = float2(0.25f, 0.75f);
	static const float2 kMistPocketThresholds = float2(0.35f, 0.7f);
	static const float kMistDetailFrequency = 3.0f;
	static const float kMistDetailAmount = 0.45f;
	static const float kMistWarpAmount = 1.25f;
	static const float kMistDetailOffset = 19.0f;
	static const float3 kMistShapeFrequency = float3(0.4f, 1.0f, 2.0f);
	static const float3 kMistEvolutionDirection = float3(0.17f, -0.23f, 0.31f);

	float3 MistShapeCoordinates(float3 position)
	{
		float2 alongWind = VolumetricFogMistShapeParameters.xy;
		float2 acrossWind = float2(-alongWind.y, alongWind.x);
		return float3(dot(position.xy, alongWind), dot(position.xy, acrossWind), position.z) * kMistShapeFrequency;
	}

	float EvaluateNearbyMistExtinction(uint3 coord, float3 positionWS)
	{
		float extinction = 0.0f;
		[branch] if (SharedData::exponentialHeightFogSettings.mistsEnabled != 0 && SharedData::exponentialHeightFogSettings.mistStrength > 0.0f)
		{
			float range = min(SharedData::exponentialHeightFogSettings.mistRange, GetVolumetricEndDistance() * kMistGridRangeFraction);
			float3 cameraWS = FrameBuffer::CameraPosAdjust.xyz;
			float3 volumeCenter = cameraWS;
			float3 absolutePosition = positionWS + cameraWS;
			float distance = length(absolutePosition - volumeCenter);
			[branch] if (distance < range)
			{
				float weatherOpticalDepth = EvaluateFogExtinctionSegment(0.0f, kMistWeatherReferenceDistance, positionWS, cameraWS) * kMistWeatherReferenceDistance;
				float pocketOpticalDepth = clamp(weatherOpticalDepth, 0.0f, kMistMaxReferenceOpticalDepth) *
				                           kMistPocketOpticalDepthScale * SharedData::exponentialHeightFogSettings.mistStrength;
				[branch] if (pocketOpticalDepth > 0.0f)
				{
					float pocketExtinction = pocketOpticalDepth / SharedData::exponentialHeightFogSettings.mistSize;

					float cornerDepth;
					float3 cellFront = ComputeCellWorldPosition(coord, 0.0f.xxx, cornerDepth);
					float3 cellBack = ComputeCellWorldPosition(coord, 1.0f.xxx, cornerDepth);
					float footprint = length(MistShapeCoordinates(cellBack - cellFront)) / SharedData::exponentialHeightFogSettings.mistSize;
					float resolvedWeight = 1.0f - smoothstep(kMistResolutionFade.x, kMistResolutionFade.y, footprint);
					[branch] if (resolvedWeight > 0.0f)
					{
						float3 noisePosition = MistShapeCoordinates(absolutePosition - float3(VolumetricFogMistDriftOffset, 0.0f)) /
						                       SharedData::exponentialHeightFogSettings.mistSize;
						float3 evolution = VolumetricFogMistShapeParameters.z * kMistEvolutionDirection;
						float3 broadNoise = ValueNoise::Evaluate3(noisePosition + evolution);
						float detailWeight = 1.0f - smoothstep(kMistResolutionFade.x, kMistResolutionFade.y, footprint * kMistDetailFrequency);
						float shape = broadNoise.x;
						[branch] if (detailWeight > 0.0f)
						{
							float detail = ValueNoise::Evaluate3(noisePosition * kMistDetailFrequency + (broadNoise.yzx - 0.5f) * kMistWarpAmount + kMistDetailOffset - evolution).x;
							shape = lerp(shape, detail, kMistDetailAmount * detailWeight);
						}
						float pockets = smoothstep(kMistPocketThresholds.x, kMistPocketThresholds.y, shape);
						float rangeWeight = 1.0f - smoothstep(range * kMistRangeFadeStart, range, distance);
						extinction = pocketExtinction * pockets * rangeWeight * resolvedWeight;
					}
				}
			}
		}
		return extinction;
	}

	// Rain curtains: nearer rain is the precipitation particles, so the shafts fade in past them.
	static const float2 kRainCurtainNearFade = float2(1024.0f, 4096.0f);
	// Distance over which a full-strength curtain in full rain reaches an optical depth of one.
	static const float kRainCurtainReferenceDistance = 6144.0f;
	// Height above the camera where the shafts fade into the cloud base.
	static const float2 kRainCurtainTopFade = float2(4096.0f, 12288.0f);
	// Share of the rain that hangs between the shafts, so gaps read as lighter rain and not clear air.
	static const float kRainCurtainFloor = 0.2f;
	static const float2 kRainCurtainThresholds = float2(0.3f, 0.75f);

	/**
	 * Extinction of the rain shafts at a cell: vertical columns from a 2D value noise drifting with the wind
	 * (VolumetricFogFarRange.zw, advanced on the CPU), scaled by Wetness Effects' rain intensity.
	 * The noise evolves slowly in time so showers build and break up as they cross the view.
	 */
	float EvaluateRainCurtainExtinction(float3 positionWS)
	{
		float strength = SharedData::exponentialHeightFogSettings.rainCurtainStrength * saturate(SharedData::wetnessEffectsSettings.Raining);
		[branch] if (strength <= 0.0f || SharedData::InInterior) return 0.0f;
		float weight = smoothstep(kRainCurtainNearFade.x, kRainCurtainNearFade.y, length(positionWS)) *
		               (1.0f - smoothstep(kRainCurtainTopFade.x, kRainCurtainTopFade.y, positionWS.z));
		[branch] if (weight <= 0.0f) return 0.0f;
		float2 position = (positionWS.xy + FrameBuffer::CameraPosAdjust.xy - VolumetricFogFarRange.zw) / SharedData::exponentialHeightFogSettings.rainCurtainSize;
		float3 noise = ValueNoise::Evaluate3(float3(position, SharedData::Timer * 0.02f));
		float shape = lerp(noise.x, ValueNoise::Evaluate3(float3(position * 2.3f + noise.yz, 7.0f)).x, 0.35f);
		float shafts = lerp(kRainCurtainFloor, 1.0f, smoothstep(kRainCurtainThresholds.x, kRainCurtainThresholds.y, shape));
		return strength * shafts * weight / kRainCurtainReferenceDistance;
	}
}

#endif
