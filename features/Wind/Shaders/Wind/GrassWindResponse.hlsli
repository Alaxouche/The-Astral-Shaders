#ifndef __GRASS_WIND_RESPONSE_HLSLI__
#define __GRASS_WIND_RESPONSE_HLSLI__

#include "Common/Random.hlsli"
#include "Wind/GrassWind.hlsli"
#include "Wind/GrassWindSpring.hlsli"

namespace GrassWindResponse
{
	float GetWindIntensityOverrideScale()
	{
		return GrassWindSpring::OverrideWindIntensity != 0u ? GrassWindSpring::WindIntensityOverride : 1.0;
	}

	/**
	 * @brief Reads the spring fields at a grass instance root.
	 * @param vanillaFlutter Skyrim's flutter for this instance (current, previous), used where the fields have no data.
	 * @param currentResponse xy bend axis, z bend angle, w compression; w is -1 where the fields have no data.
	 */
	void Sample(float2 instanceCoordinates, float2 rootWorldPosition, float2 previousRootWorldPosition,
		float3x3 worldMatrix, float3x3 previousWorldMatrix, float2 vanillaFlutter,
		out float4 currentResponse, out float4 previousResponse, out float2 flutter)
	{
		currentResponse = previousResponse = float4(0.0f, 0.0f, 0.0f, -1.0f);
		float intensityScale = GetWindIntensityOverrideScale();
		flutter = vanillaFlutter * intensityScale;
		[branch] if (GrassWindSpring::EnableAmbientGrassWind != 0u)
		{
			uint currentField = GrassWindSpring::SelectField(rootWorldPosition, false);
			uint previousField = GrassWindSpring::SelectField(previousRootWorldPosition, true);
			if (GrassWindSpring::HasTemporalCoverage(
					currentField, previousField, rootWorldPosition, previousRootWorldPosition)) {
				float4 currentSample = GrassWindSpring::SampleCurrent(currentField, rootWorldPosition);
				float4 previousSample = GrassWindSpring::SamplePrevious(previousField, previousRootWorldPosition);
				float responseScale = lerp(0.9, 1.1, Random::InterleavedGradientNoise(instanceCoordinates));
				float3 currentAxis, previousAxis;
				GrassWindSpring::ResolveModelBend(currentSample, responseScale, worldMatrix,
					GrassWindSpring::Fields[currentField].MaximumTiltRadians,
					GrassWindSpring::CompressionToBend, currentAxis, currentResponse.z, currentResponse.w);
				GrassWindSpring::ResolveModelBend(previousSample, responseScale, previousWorldMatrix,
					GrassWindSpring::Fields[previousField].MaximumTiltRadians,
					GrassWindSpring::CompressionToBend, previousAxis, previousResponse.z, previousResponse.w);
				currentResponse.xy = currentAxis.xy;
				previousResponse.xy = previousAxis.xy;
				float fieldStrength = max(GrassWindSpring::FlutterStrength, 0.0f) * intensityScale;
				flutter = float2(currentSample.w, previousSample.w) * fieldStrength;
			}
		}
	}

	/**
	 * @brief Displacement of one grass vertex from a sampled response: spring bend and gust flutter, or
	 * Skyrim's own wind displacement where the response carries no field data.
	 */
	float3 Apply(float tipWeight, float modelHeight, float rootHeight, float bladeReach,
		float4 response, float flutter, float3 windVector, out float3 bendAxis, out float bendAngle)
	{
		bendAxis = float3(response.xy, 0.0);
		float3 displacement = 0.0f.xxx;
		if (GrassWindSpring::EnableSpringBend != 0u) {
			displacement = GrassWind::CalculateAmbientDisplacement(
				tipWeight, modelHeight, rootHeight, bendAxis, response.z, response.w, bendAngle);
		} else {
			bendAngle = 0.0f;
		}
		if (GrassWindSpring::EnableAmbientGrassWind != 0u && response.w >= 0.0f) {
			float3 flutterDisplacement = GrassWind::CalculateFlutterDisplacement(
				tipWeight, bladeReach, bendAxis, flutter);
			return displacement + GrassWind::RotateVector(flutterDisplacement, bendAxis, bendAngle);
		}
		float3 vanillaDisplacement = float3(windVector.xy, 0.0) *
		                             (windVector.z * flutter * (0.5 * tipWeight * tipWeight));
		return displacement + GrassWind::RotateVector(vanillaDisplacement, bendAxis, bendAngle);
	}
}

#endif  // __GRASS_WIND_RESPONSE_HLSLI__
