#ifndef __GRASS_WIND_DEPENDENCY_HLSL__
#define __GRASS_WIND_DEPENDENCY_HLSL__

#include "Common/Math.hlsli"

namespace GrassWind
{
	static const float FlutterDisplacementRatio = 0.25f;

	/** @brief Skyrim's grass flutter waveform for an arbitrary phase. */
	float CalculateFlutterWave(float phase)
	{
		float windAngle = 0.4 * phase;
		float windAngleSin, windAngleCos;
		sincos(windAngle, windAngleSin, windAngleCos);

		float windTmp3 = 0.2 * cos(Math::PI * windAngleCos);
		float windTmp1 = sin(Math::PI * windAngleSin);
		float windTmp2 = sin(Math::TAU * windAngleSin);
		return (windTmp1 + windTmp2) * 0.3 + windTmp3;
	}

	/** @brief Rodrigues rotation of a vector around a unit axis. */
	float3 RotateVector(float3 inputVector, float3 axis, float angle)
	{
		float angleSin, angleCos;
		sincos(angle, angleSin, angleCos);
		return inputVector * angleCos + cross(axis, inputVector) * angleSin +
		       axis * dot(axis, inputVector) * (1.0 - angleCos);
	}

	float3 CalculateFlutterDisplacement(
		float tipWeight, float bladeReach, float3 bendAxis, float flutter)
	{
		float axisLength = length(bendAxis.xy);
		if (axisLength <= EPSILON_WIND_RESPONSE)
			return 0.0f.xxx;
		float3 flutterDirection = cross(bendAxis / axisLength, float3(0.0f, 0.0f, 1.0f));
		float weight = saturate(tipWeight);
		float flutterDrive = flutter * (weight * weight);
		float windPower = bladeReach * FlutterDisplacementRatio * flutterDrive;
		return flutterDirection * windPower;
	}

	/** @brief Deforms a grass vertex from an already-resolved rigid bend. */
	float3 CalculateAmbientDisplacement(
		float tipWeight, float modelHeight, float instanceBaseHeight, float3 bendAxis,
		float rigidBendAngle, float rigidCompression, out float bendAngle)
	{
		float deformationWeight = saturate(tipWeight);
		bendAngle = rigidBendAngle * deformationWeight;
		float compression = saturate(rigidCompression * deformationWeight);

		float3 relativePosition = float3(0.0, 0.0, max(modelHeight - instanceBaseHeight, 0.0));
		float3 deformedPosition = RotateVector(relativePosition, bendAxis, bendAngle);
		deformedPosition.z *= 1.0 - compression;
		return deformedPosition - relativePosition;
	}
}

#endif  // __GRASS_WIND_DEPENDENCY_HLSL__
