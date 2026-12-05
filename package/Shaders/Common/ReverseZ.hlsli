#ifndef __REVERSE_Z_DEPENDENCY_HLSL__
#define __REVERSE_Z_DEPENDENCY_HLSL__

// Reverse-Z helpers used by the Open Shaders grass shaders. FarPlaneDepth, ToNativeDepth and
// ToStandardDepth live in FrameBuffer.hlsli here; this adds the rest of Open Shaders' ReverseZ.hlsli.

#include "Common/FrameBuffer.hlsli"

#ifndef SCENE_DEPTH_FORMAT
#	ifdef REVERSE_Z
#		define SCENE_DEPTH_FORMAT float
#	else
#		define SCENE_DEPTH_FORMAT unorm float
#	endif
#endif

namespace FrameBuffer
{
	float NearPlaneDepth()
	{
		return 1.0 - FarPlaneDepth();
	}

	/** @brief The nearer of two raw depths under the active convention. */
	float NearerDepth(float a, float b)
	{
#ifdef REVERSE_Z
		return max(a, b);
#else
		return min(a, b);
#endif
	}

	/** @brief The farther of two raw depths under the active convention. */
	float FartherDepth(float a, float b)
	{
#ifdef REVERSE_Z
		return min(a, b);
#else
		return max(a, b);
#endif
	}

	/** @brief True when a is strictly nearer than b under the active convention. */
	bool IsNearerDepth(float a, float b)
	{
#ifdef REVERSE_Z
		return a > b;
#else
		return a < b;
#endif
	}

	/** @brief The nearest of four raw depths under the active convention. */
	float NearestDepth(float4 v)
	{
		return NearerDepth(NearerDepth(v.x, v.y), NearerDepth(v.z, v.w));
	}

	/** @brief The farthest of four raw depths under the active convention. */
	float FarthestDepth(float4 v)
	{
		return FartherDepth(FartherDepth(v.x, v.y), FartherDepth(v.z, v.w));
	}
}

#endif  //__REVERSE_Z_DEPENDENCY_HLSL__
