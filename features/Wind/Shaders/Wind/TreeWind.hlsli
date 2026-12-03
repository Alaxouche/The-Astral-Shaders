#ifndef __TREE_BEND_WIND_DEPENDENCY_HLSL__
#define __TREE_BEND_WIND_DEPENDENCY_HLSL__

// Wind bending of loaded trees, shared by the Lighting and Utility vertex shaders. Per-draw tree data
// comes from Permutation::TreeWind*, the wind from the tree spring rings (Wind/TreeWindSpring.hlsli).
// Tree Wind's LOD sway lives in namespace TreeWind; this one is TreeBendWind.

#include "Common/Math.hlsli"
#include "Common/Permutation.hlsli"
#include "Wind/TransientWindImpulse.hlsli"
#include "Wind/TreeWindSpring.hlsli"

namespace TreeBendWind
{
	namespace Detail
	{
		static const float TRANSIENT_LEAF_FLUTTER_GAIN = 3.0;
		static const float TRANSIENT_LEAF_STRUCTURAL_COUPLING = 0.75;

		float GetLeafFlutterGain()
		{
			return max(TreeWindSpring::TreeResponse.y, 0.0) * max(Permutation::TreeWindShape.w, 0.0);
		}

		float GetBendSensitivity()
		{
			return max(TreeWindSpring::TreeResponse.x, 0.0) * max(Permutation::TreeWindShape.z, 0.0);
		}

		WindField::TransientImpulseSample UnpackTransientSample(float4 packedSample, bool immediate)
		{
			WindField::TransientImpulseSample sample;
			float2 velocity = immediate ? packedSample.zw : packedSample.xy;
			sample.velocity = float3(velocity, 0.0f);
			sample.intensity = length(velocity);
			return sample;
		}

		WindField::TransientImpulseSample SampleTransientAt(float3 worldPosition, bool previous, bool immediate)
		{
			return UnpackTransientSample(TreeWindSpring::SampleTransient(worldPosition, previous), immediate);
		}

		WindField::TransientImpulseSample ResolveTransientSample(
			float treeHeight,
			WindField::TransientImpulseSample baseSample,
			WindField::TransientImpulseSample middleSample,
			WindField::TransientImpulseSample topSample)
		{
			WindField::TransientImpulseSample sample;
			sample.velocity = 0.0.xxx;
			sample.intensity = max(baseSample.intensity, max(middleSample.intensity, topSample.intensity));
			if (treeHeight <= EPSILON_WIND_HEIGHT || sample.intensity <= EPSILON_WIND_GEOMETRY)
				return sample;

			float2 combinedVelocity = baseSample.velocity.xy + middleSample.velocity.xy + topSample.velocity.xy;
			float combinedSpeed = length(combinedVelocity);
			float strongestSpeed = max(length(baseSample.velocity.xy),
				max(length(middleSample.velocity.xy), length(topSample.velocity.xy)));
			sample.velocity.xy = combinedSpeed > EPSILON_WIND_RESPONSE ? combinedVelocity * (strongestSpeed / combinedSpeed) : 0.0.xx;
			return sample;
		}
	}

	/** @brief True while the current draw is a loaded tree that bends. */
	bool IsEnabled()
	{
		return Permutation::TreeWindProbeBase.w > 0.5;
	}

	/** @brief Bends the common tree axis at constant arc length and carries detail motion with it. */
	float3 GetWorldDisplacement(float3 restPosition, float3 animatedPosition,
		row_major float3x4 worldMatrix, float2 windVelocity, out float3x3 normalTransform)
	{
		normalTransform = (float3x3)Math::IdentityMatrix;
		float3 root = mul(worldMatrix, float4(Permutation::TreeWindProbeBase.xyz, 1.0)).xyz;
		float3 treeAxis = mul(worldMatrix, float4(Permutation::TreeWindProbeTop.xyz - Permutation::TreeWindProbeBase.xyz, 0.0)).xyz;
		float treeHeight = length(treeAxis);
		if (Permutation::TreeWindProbeTop.w <= EPSILON_WIND_HEIGHT || treeHeight <= EPSILON_WIND_HEIGHT)
			return 0.0.xxx;
		treeAxis /= treeHeight;

		float upperBendRange = max(Permutation::TreeWindShape.x * 0.01, 0.05);
		float bendLength = treeHeight * upperBendRange;
		float bendStart = treeHeight - bendLength;
		float vertexHeight = dot(restPosition - root, treeAxis);
		float arcLength = clamp(vertexHeight - bendStart, 0.0, bendLength);
		if (arcLength <= 0.0)
			return 0.0.xxx;

		float bendStrength = max(Permutation::TreeWindShape.y, 0.0) * 0.01 * Detail::GetBendSensitivity();
		float3 bendDirection = float3(windVelocity, 0.0);
		bendDirection -= treeAxis * dot(bendDirection, treeAxis);
		float windStrength = length(bendDirection);
		if (windStrength <= EPSILON_WIND_RESPONSE || bendStrength <= 0.0)
			return 0.0.xxx;
		bendDirection /= windStrength;

		float slopeRate = 2.0 * bendStrength * windStrength / (upperBendRange * bendLength);
		float slope = slopeRate * arcLength;
		float slopeSquared = slope * slope;
		float tangentLength = sqrt(1.0 + slopeSquared);
		float bendCos = rcp(tangentLength);
		float bendSin = slope * bendCos;
		float horizontalDistance = arcLength * slope / (tangentLength + 1.0);
		float verticalDistance = arcLength * (slopeSquared < EPSILON_WIND_GEOMETRY ?
												 1.0 - slopeSquared / 6.0 + 3.0 * slopeSquared * slopeSquared / 40.0 :
												 log(slope + tangentLength) / slope);
		float3 bentDirection = bendDirection * bendCos - treeAxis * bendSin;
		float3 bentAxis = treeAxis * bendCos + bendDirection * bendSin;
		float3 directionChange = bentDirection - bendDirection;
		float3 axisChange = bentAxis - treeAxis;
		float3x3 rotation = (float3x3)Math::IdentityMatrix + float3x3(
																 directionChange.x * bendDirection + axisChange.x * treeAxis,
																 directionChange.y * bendDirection + axisChange.y * treeAxis,
																 directionChange.z * bendDirection + axisChange.z * treeAxis);

		float3 radialPosition = restPosition - root - treeAxis * vertexHeight;
		float curvature = vertexHeight < treeHeight ? slopeRate / (1.0 + slopeSquared) : 0.0;
		float axialScale = 1.0 - curvature * dot(radialPosition, bendDirection);
		// Wide crowns in strong wind reach curvature * radius >= 1: the exact inverse-transpose then scales the
		// axial normal component by 1/0 or flips its sign, folding every leaf normal onto the trunk axis (the
		// crown turns pale, lit by the sky alone). Kept to a 1:4 stretch either way, the shading stays plausible.
		float inverseAxialScale = rcp(clamp(axialScale, 0.25, 4.0));
		normalTransform = mul(rotation, (float3x3)Math::IdentityMatrix +
											(inverseAxialScale - 1.0) * float3x3(treeAxis.x * treeAxis, treeAxis.y * treeAxis, treeAxis.z * treeAxis));
		float3 centerDisplacement = bendDirection * horizontalDistance + treeAxis * (verticalDistance - arcLength);
		float3 sectionPosition = radialPosition + treeAxis * max(vertexHeight - treeHeight, 0.0) + (animatedPosition - restPosition);
		float3 displacement = centerDisplacement + mul(rotation, sectionPosition) - sectionPosition;
		// A non-finite wind sample must not take the whole tree with it.
		if (any(!isfinite(displacement)) || any(!isfinite(normalTransform[0])) || any(!isfinite(normalTransform[1])) || any(!isfinite(normalTransform[2]))) {
			normalTransform = (float3x3)Math::IdentityMatrix;
			return 0.0.xxx;
		}
		return displacement;
	}

	struct SamplePositions
	{
		float3 base;
		float3 middle;
		float3 top;
	};

	/** @brief World positions of the trunk base, middle and crown top; @p worldOffset turns camera-relative into absolute. */
	SamplePositions BuildSamplePositions(row_major float3x4 worldMatrix, float3 worldOffset)
	{
		SamplePositions positions;
		positions.base = mul(worldMatrix, float4(Permutation::TreeWindProbeBase.xyz, 1.0)).xyz + worldOffset;
		positions.top = mul(worldMatrix, float4(Permutation::TreeWindProbeTop.xyz, 1.0)).xyz + worldOffset;
		positions.middle = (positions.base + positions.top) * 0.5;
		return positions;
	}

	struct Sample
	{
		float3 trunkVelocity;
		float leafAnimationStrength;
	};

	namespace Detail
	{
		Sample ResolveAmbientSample(float2 velocity)
		{
			Sample sample;
			sample.trunkVelocity = float3(velocity, 0.0f);
			sample.leafAnimationStrength = length(velocity) * GetLeafFlutterGain();
			return sample;
		}

		float3 LimitTrunkTransientVelocity(float3 transientVelocity)
		{
			float responseSpeed = length(transientVelocity) * GetBendSensitivity();
			float maximumResponse = max(Permutation::TreeWindTransient.x, 0.0f);
			if (maximumResponse <= EPSILON_WIND_RESPONSE)
				return 0.0.xxx;
			float responseRatio = responseSpeed / maximumResponse;
			return transientVelocity * rsqrt(1.0 + responseRatio * responseRatio);
		}

		Sample ResolveSample(WindField::TransientImpulseSample trunkTransientSample,
			WindField::TransientImpulseSample leafTransientSample, float2 filteredAmbientVelocity)
		{
			Sample sample = ResolveAmbientSample(filteredAmbientVelocity);
			float3 trunkTransientVelocity = LimitTrunkTransientVelocity(
				trunkTransientSample.velocity * max(Permutation::TreeWindTransient.z, 0.0f));
			float leafTransientInfluence = max(Permutation::TreeWindTransient.w, 0.0f);
			float transientLeafSpeed = length(leafTransientSample.velocity.xy) +
			                           length(trunkTransientSample.velocity.xy) * TRANSIENT_LEAF_STRUCTURAL_COUPLING;
			float transientLeafAnimationStrength = min(
				transientLeafSpeed * TRANSIENT_LEAF_FLUTTER_GAIN * leafTransientInfluence,
				max(Permutation::TreeWindTransient.y, 0.0f));
			sample.trunkVelocity += trunkTransientVelocity;
			sample.leafAnimationStrength += transientLeafAnimationStrength;
			return sample;
		}

		WindField::TransientImpulseSample SampleStructuralTransient(SamplePositions positions, bool previous)
		{
			return ResolveTransientSample(
				Permutation::TreeWindProbeTop.w,
				SampleTransientAt(positions.base, previous, false),
				SampleTransientAt(positions.middle, previous, false),
				SampleTransientAt(positions.top, previous, false));
		}

		WindField::TransientImpulseSample SampleImmediateTransient(SamplePositions positions, bool previous)
		{
			return ResolveTransientSample(
				Permutation::TreeWindProbeTop.w,
				SampleTransientAt(positions.base, previous, true),
				SampleTransientAt(positions.middle, previous, true),
				SampleTransientAt(positions.top, previous, true));
		}
	}

	/** @brief Trunk wind and leaf flutter strength of a tree, for the current or the previous frame. */
	Sample SampleTree(SamplePositions positions, bool previous)
	{
		const float2 ambient = TreeWindSpring::SampleAmbient(positions.base.xy, previous);
		Sample sample = Detail::ResolveAmbientSample(ambient);
		[branch] if (TreeWindSpring::TransientHistoryMask != 0u)
			sample = Detail::ResolveSample(
				Detail::SampleStructuralTransient(positions, previous),
				Detail::SampleImmediateTransient(positions, previous),
				ambient);
		return sample;
	}

	/** @brief As SampleTree, with leaf flutter from the gusts at the leaf itself. */
	Sample SampleTree(SamplePositions positions, float3 leafWorldPosition, bool previous)
	{
		const float2 ambient = TreeWindSpring::SampleAmbient(positions.base.xy, previous);
		Sample sample = Detail::ResolveAmbientSample(ambient);
		[branch] if (TreeWindSpring::TransientHistoryMask != 0u)
			sample = Detail::ResolveSample(
				Detail::SampleStructuralTransient(positions, previous),
				Detail::SampleTransientAt(leafWorldPosition, previous, true),
				ambient);
		return sample;
	}
}

#endif  // __TREE_BEND_WIND_DEPENDENCY_HLSL__
