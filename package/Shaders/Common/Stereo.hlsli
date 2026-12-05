#ifndef __STEREO_DEPENDENCY_HLSL__
#define __STEREO_DEPENDENCY_HLSL__

// Flat-screen subset of Open Shaders' Stereo namespace (Common/VR.hlsli), for the ported grass shaders.
// This fork renders one view, so every eye index is 0 and stereo UVs are the mono UVs.

namespace Stereo
{
	/** @brief Eye-specific UV in a side-by-side stereo buffer; unchanged with one view. */
	float2 ConvertToStereoUV(float2 uv, uint a_eyeIndex, uint a_invertY = 0)
	{
		return uv;
	}

	float3 ConvertToStereoUV(float3 uv, uint a_eyeIndex, uint a_invertY = 0)
	{
		return uv;
	}

	float4 ConvertToStereoUV(float4 uv, uint a_eyeIndex, uint a_invertY = 0)
	{
		return uv;
	}

	/** @brief Pixel coordinate for screen noise that stays stable per eye; the pixel itself with one view. */
	float2 EyeStableNoiseCoord(float2 sbsPixel, float2 bufferDim)
	{
		return sbsPixel;
	}

#if defined(PSHADER)
	/** @brief Eye index of a pixel: always 0 with one view. */
	uint GetEyeIndexPS(float4 position, float4 offset = 0.0.xxxx)
	{
		return 0;
	}
#endif  // PSHADER

#ifdef VSHADER
	struct VR_OUTPUT
	{
		float4 VRPosition;
		float ClipDistance;
		float CullDistance;
	};

	/** @brief Eye index of a vertex: always 0 with one view. */
	uint GetEyeIndexVS(uint instanceID = 0)
	{
		return 0;
	}

	/** @brief Stereo clip outputs; all zero with one view, where callers do not read them. */
	VR_OUTPUT GetVRVSOutput(float4 clipPos, uint a_eyeIndex = 0)
	{
		VR_OUTPUT vsout = (VR_OUTPUT)0;
		return vsout;
	}
#endif  // VSHADER
}

#endif  //__STEREO_DEPENDENCY_HLSL__
