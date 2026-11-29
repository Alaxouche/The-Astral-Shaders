#ifndef __WIND_FIELD_DEPENDENCY_HLSL__
#define __WIND_FIELD_DEPENDENCY_HLSL__

#include "Common/Math.hlsli"
#include "Wind/TransientWindImpulse.hlsli"
#include "Wind/WindFieldTypes.hlsli"

namespace WindField
{
	// Mirrors Wind::WindFieldGPUData. Only the grass spring compute shader reads the field.
	cbuffer WindFieldData : register(b1)
	{
		WindTuning Tuning;
		Field Current;
		Field Transition;
		// x current/transition blend, y unused, z gust advection speed, w timer in seconds
		float4 TransitionData;
		// x active transient sources
		uint4 ActiveCounts;
		TransientWindSource TransientImpulses[TransientImpulseCapacity];
	};

	namespace Detail
	{
		static const float MinimumDivisor = EPSILON_WIND_GEOMETRY;

		uint2 Pcg2D(uint2 value, WindTuning tuning)
		{
			value = value * tuning.pcgMultiplier + tuning.pcgIncrement;
			value.x += value.y * tuning.pcgMultiplier;
			value.y += value.x * tuning.pcgMultiplier;
			value ^= value >> 16u;
			value.x += value.y * tuning.pcgMultiplier;
			value.y += value.x * tuning.pcgMultiplier;
			return value ^ (value >> 16u);
		}

		float2 GetGradient(uint2 latticePosition, uint seed, WindTuning tuning)
		{
			uint2 hash = Pcg2D(latticePosition ^ uint2(seed, seed ^ tuning.gradientSeedMix), tuning);
			float2 gradient = float2(hash >> 8u) * (2.0f / 16777215.0f) - 1.0f;
			return gradient * rsqrt(max(dot(gradient, gradient), MinimumDivisor));
		}

		float GradientNoise(float2 position, uint seed, WindTuning tuning)
		{
			float2 latticePosition = floor(position);
			float2 offset = position - latticePosition;
			uint2 lattice = asuint(int2(latticePosition));

			float value00 = dot(GetGradient(lattice, seed, tuning), offset);
			float value10 = dot(
				GetGradient(lattice + uint2(1u, 0u), seed, tuning), offset - float2(1.0f, 0.0f));
			float value01 = dot(
				GetGradient(lattice + uint2(0u, 1u), seed, tuning), offset - float2(0.0f, 1.0f));
			float value11 = dot(
				GetGradient(lattice + uint2(1u, 1u), seed, tuning), offset - float2(1.0f, 1.0f));

			float2 fade = offset * offset * offset * (offset * (offset * 6.0f - 15.0f) + 10.0f);
			return lerp(lerp(value00, value10, fade.x), lerp(value01, value11, fade.x), fade.y) * 0.70710678f;
		}

		float Smoothstep(float minimum, float maximum, float value)
		{
			float range = max(maximum - minimum, MinimumDivisor);
			float amount = saturate((value - minimum) / range);
			return amount * amount * (3.0f - 2.0f * amount);
		}

		float SampleAmbientGust(float3 worldPosition, Field field, WindTuning tuning,
			out float turbulentGust)
		{
			float gustScale = max(abs(tuning.gustScale), MinimumDivisor);
			float frontAspectRatio = max(abs(tuning.frontAspectRatio), MinimumDivisor);
			float2 frontCoordinate = float2(
				(dot(worldPosition.xy, field.direction.xy) - max(field.travelDistance, 0.0f)) / gustScale,
				dot(worldPosition.xy, field.crosswind.xy) / (gustScale * frontAspectRatio));
			float distortionStrength = max(tuning.distortionStrength, 0.0f);
			if (distortionStrength > 0.0f) {
				float distortionScale = max(abs(tuning.distortionScale), MinimumDivisor);
				float distortionTime = max(field.travelDistance, 0.0f) / gustScale *
				                       max(tuning.distortionSpeed, 0.0f);
				float2 distortionCoordinate = frontCoordinate / distortionScale +
				                              float2(distortionTime * 0.37f, distortionTime * -0.23f);
				float2 distortion = float2(
					GradientNoise(distortionCoordinate, tuning.broadGustSeed ^ 0x68BC21EBu, tuning),
					GradientNoise(distortionCoordinate.yx + float2(17.0f, 29.0f),
						tuning.turbulentGustSeed ^ 0x02E5BE93u, tuning));
				frontCoordinate += distortion * distortionStrength;
			}
			float broadGust = GradientNoise(frontCoordinate, tuning.broadGustSeed, tuning);
			float detailScaleRatio = max(abs(tuning.detailScaleRatio), MinimumDivisor);
			float detailCrosswindScaleRatio = max(abs(tuning.detailCrosswindScaleRatio), MinimumDivisor);
			float2 detailCoordinate = float2(
				frontCoordinate.x / detailScaleRatio + frontCoordinate.y * tuning.turbulenceSkew,
				frontCoordinate.y / detailCrosswindScaleRatio);
			turbulentGust = GradientNoise(detailCoordinate, tuning.turbulentGustSeed, tuning);
			float turbulenceStrength = max(tuning.turbulenceStrength, 0.0f);
			float normalizedGust =
				(broadGust + turbulentGust * turbulenceStrength) / (1.0f + turbulenceStrength) * 0.5f + 0.5f;
			return Smoothstep(min(tuning.contrastLow, tuning.contrastHigh),
				max(tuning.contrastLow, tuning.contrastHigh), normalizedGust);
		}
	}

	WindSample SampleField(float3 worldPosition, Field field, WindTuning tuning)
	{
		WindSample sample;
		sample.ambientGust = Detail::SampleAmbientGust(
			worldPosition, field, tuning, sample.ambientTurbulence);
		sample.transientImpulse = 0.0f;
		float gustMultiplier = max(1.0f + (sample.ambientGust * 2.0f - 1.0f) * max(tuning.gustAmplitude, 0.0f), 0.0f);
		sample.velocity = field.direction * (max(field.speed, 0.0f) * gustMultiplier);
		return sample;
	}

	/** @brief Ambient wind at a world position, blending the outgoing field into the current one during a direction change. */
	Components SampleCurrentComponents(float3 worldPosition)
	{
		WindSample currentSample = SampleField(worldPosition, Current, Tuning);
		float3 currentBaseVelocity = Current.direction * max(Current.speed, 0.0f);
		float blend = TransitionData.x;
		Components components;
		if (blend >= 1.0f) {
			components.baseAmbientVelocity = currentBaseVelocity;
			components.gustVelocity = currentSample.velocity - currentBaseVelocity;
			components.ambientGust = currentSample.ambientGust;
			components.ambientTurbulence = currentSample.ambientTurbulence;
		} else {
			WindSample previousSample = SampleField(worldPosition, Transition, Tuning);
			float3 previousBaseVelocity = Transition.direction * max(Transition.speed, 0.0f);
			float transition = saturate(blend);
			components.baseAmbientVelocity = lerp(previousBaseVelocity, currentBaseVelocity, transition);
			components.gustVelocity = lerp(previousSample.velocity, currentSample.velocity, transition) -
			                          components.baseAmbientVelocity;
			components.ambientGust = lerp(previousSample.ambientGust, currentSample.ambientGust, transition);
			components.ambientTurbulence = lerp(
				previousSample.ambientTurbulence, currentSample.ambientTurbulence, transition);
		}
		components.transientVelocity = 0.0f;
		components.transientImpulse = 0.0f;
		return components;
	}
}

#endif  // __WIND_FIELD_DEPENDENCY_HLSL__
