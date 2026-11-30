#ifndef __TREE_WIND_SPRING_DEPENDENCY_HLSL__
#define __TREE_WIND_SPRING_DEPENDENCY_HLSL__

#include "Common/DampedSpring.hlsli"
#include "Common/Math.hlsli"

namespace TreeWindSpring
{
	static const uint FieldCount = 3u;
	static const uint TransientHeightCount = 3u;

	struct FieldData
	{
		float2 FieldMinimum;
		float2 PreviousFieldMinimum;
		float FieldHeight;
		float FrameTime;
		float FieldSize;
		uint TextureSize;
		uint Initialize;
		uint FieldAvailable;
		float MaxDistance;
		float PreviousFieldHeight;
	};

	// Mirrors TreeWindSpringData in src/Features/Wind/TreeWindState.h. Lighting and Utility read it at VS b8:
	// Tree Wind (LOD sway) keeps b3 and t120, so the tree rings sit around it.
#if defined(TREE_WIND_SPRING_COMPUTE)
	cbuffer SpringField : register(b0)
#else
	cbuffer SpringField : register(b8)
#endif
	{
		FieldData Fields[FieldCount];
		uint ActiveField;
		float SpringFrequency;
		float SpringDamping;
		float GustScale;
		float GustSoftLimit;
		uint TransientFieldMask;
		float TransientSpringFrequency;
		float TransientSpringDamping;
		uint TransientHistoryMask;
		float3 SpringPadding;
		// Mean wind outside the rings: xy current, zw previous frame.
		float4 AmbientWind;
		// Shared tree response: x trunk bend sensitivity, y leaf flutter gain, zw unused.
		float4 TreeResponse;
	};

	float GetTransientHeightHalfRange(uint fieldIndex)
	{
		return clamp(Fields[fieldIndex].MaxDistance * 0.0625f, 1024.0f, 4096.0f);
	}

#if !defined(TREE_WIND_SPRING_COMPUTE)
	Texture2D<float2> ResponseFields[FieldCount] : register(t111);
	Texture2D<float2> PreviousResponseFields[FieldCount] : register(t114);
	Texture2DArray<float4> TransientFields[FieldCount] : register(t121);
	Texture2DArray<float4> PreviousTransientFields[FieldCount] : register(t124);
	SamplerState ResponseSampler : register(s14);

	bool Contains(float2 worldPosition, float2 fieldMinimum, float fieldSize)
	{
		float2 uv = (worldPosition - fieldMinimum) / fieldSize;
		return all(uv >= 0.0f) && all(uv <= 1.0f);
	}

	uint SelectField(float2 worldPosition, bool previous)
	{
		float2 fieldCenter = (previous ? Fields[0].PreviousFieldMinimum : Fields[0].FieldMinimum) + Fields[0].FieldSize * 0.5f;
		float distance = length(worldPosition - fieldCenter);
		if (distance < Fields[0].MaxDistance)
			return 0u;
		if (distance < Fields[1].MaxDistance)
			return 1u;
		return 2u;
	}

	bool IsInQualityRange(uint fieldIndex, float2 worldPosition, bool previous)
	{
		float2 fieldMinimum = previous ? Fields[0].PreviousFieldMinimum : Fields[0].FieldMinimum;
		float2 fieldCenter = fieldMinimum + Fields[0].FieldSize * 0.5f;
		float distance = length(worldPosition - fieldCenter);
		float minimumDistance = fieldIndex == 0u ? 0.0f : Fields[fieldIndex - 1u].MaxDistance;
		return distance >= minimumDistance && distance < Fields[fieldIndex].MaxDistance;
	}

	float2 SampleResponseField(uint fieldIndex, float2 uv, bool previous)
	{
		float2 response = 0.0f.xx;
		if (fieldIndex == 0u)
			response = previous ? PreviousResponseFields[0].SampleLevel(ResponseSampler, uv, 0.0f) : ResponseFields[0].SampleLevel(ResponseSampler, uv, 0.0f);
		else if (fieldIndex == 1u)
			response = previous ? PreviousResponseFields[1].SampleLevel(ResponseSampler, uv, 0.0f) : ResponseFields[1].SampleLevel(ResponseSampler, uv, 0.0f);
		else
			response = previous ? PreviousResponseFields[2].SampleLevel(ResponseSampler, uv, 0.0f) : ResponseFields[2].SampleLevel(ResponseSampler, uv, 0.0f);
		return response;
	}

	float4 SampleTransientSlice(uint fieldIndex, float2 uv, uint heightIndex, bool previous)
	{
		float4 transientSample = 0.0f.xxxx;
		float3 coordinate = float3(uv, heightIndex);
		if (fieldIndex == 0u)
			transientSample = previous ? PreviousTransientFields[0].SampleLevel(ResponseSampler, coordinate, 0.0f) : TransientFields[0].SampleLevel(ResponseSampler, coordinate, 0.0f);
		else if (fieldIndex == 1u)
			transientSample = previous ? PreviousTransientFields[1].SampleLevel(ResponseSampler, coordinate, 0.0f) : TransientFields[1].SampleLevel(ResponseSampler, coordinate, 0.0f);
		else
			transientSample = previous ? PreviousTransientFields[2].SampleLevel(ResponseSampler, coordinate, 0.0f) : TransientFields[2].SampleLevel(ResponseSampler, coordinate, 0.0f);
		return transientSample;
	}

	float4 InterpolateTransient(uint fieldIndex, float2 uv, float worldHeight, bool previous)
	{
		float heightHalfRange = GetTransientHeightHalfRange(fieldIndex);
		float fieldHeight = previous ? Fields[fieldIndex].PreviousFieldHeight : Fields[fieldIndex].FieldHeight;
		float heightCoordinate = saturate((worldHeight - (fieldHeight - heightHalfRange)) / (2.0f * heightHalfRange)) *
		                         (TransientHeightCount - 1u);
		uint lowerHeight = min((uint)floor(heightCoordinate), TransientHeightCount - 1u);
		uint upperHeight = min(lowerHeight + 1u, TransientHeightCount - 1u);
		return lerp(
			SampleTransientSlice(fieldIndex, uv, lowerHeight, previous),
			SampleTransientSlice(fieldIndex, uv, upperHeight, previous),
			frac(heightCoordinate));
	}

	/** @brief Samples packed structural response (xy) and immediate leaf velocity (zw) of the transient cache. */
	float4 SampleTransient(float3 worldPosition, bool previous)
	{
		uint fieldIndex = SelectField(worldPosition.xy, previous);
		FieldData field = Fields[fieldIndex];
		float2 fieldMinimum = previous ? field.PreviousFieldMinimum : field.FieldMinimum;
		if (field.FieldAvailable == 0u ||
			!IsInQualityRange(fieldIndex, worldPosition.xy, previous) ||
			!Contains(worldPosition.xy, fieldMinimum, field.FieldSize))
			return 0.0f.xxxx;
		float2 uv = saturate((worldPosition.xy - fieldMinimum) / field.FieldSize);
		return InterpolateTransient(fieldIndex, uv, worldPosition.z, previous);
	}

	/** @brief Returns the combined tree response, or the mean wind outside the rings. */
	float2 SampleAmbient(float2 worldPosition, bool previous)
	{
		uint fieldIndex = SelectField(worldPosition, previous);
		FieldData field = Fields[fieldIndex];
		float2 fieldMinimum = previous ? field.PreviousFieldMinimum : field.FieldMinimum;
		if (field.FieldAvailable == 0u ||
			!IsInQualityRange(fieldIndex, worldPosition, previous) ||
			!Contains(worldPosition, fieldMinimum, field.FieldSize))
			return previous ? AmbientWind.zw : AmbientWind.xy;
		float2 uv = saturate((worldPosition - fieldMinimum) / field.FieldSize);
		return SampleResponseField(fieldIndex, uv, previous);
	}
#endif
}

#endif  // __TREE_WIND_SPRING_DEPENDENCY_HLSL__
