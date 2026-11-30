#ifndef __MOTION_BLUR_COMMON_HLSLI__
#define __MOTION_BLUR_COMMON_HLSLI__

/**
 * Motion Blur - shared constants
 *
 * Layout matches MotionBlur::MotionBlurConstantBuffer. Every velocity stored by these passes is a
 * blur vector in output pixels: its length is how far the pixel smears to each side.
 */

cbuffer MotionBlurCB : register(b0)
{
	row_major float4x4 g_ClipToPrevClip;  // current clip -> previous clip for a static point (row vector)
	float4 g_Resolution;                  // xy: target texture size, zw: active (dynamic resolution) size
	float4 g_VelocityParams;              // x: motion pixels -> blur pixels, yz: motion-vector source/display scale, w: max blur radius (pixels)
	float4 g_Params;                      // x: object motion dead zone (pixels), y: first-person max linear depth, z: scene colour gamma
	uint4 g_Modes;                        // x: motion source, y: blur axes, z: first-person model, w: tile size (pixels)
	uint4 g_Tiles;                        // xy: tile count, z: sample count (even), w: debug view
}

#define MB_SOURCE_CAMERA_AND_OBJECTS 0
#define MB_SOURCE_OBJECTS 1
#define MB_SOURCE_CAMERA 2

#define MB_AXES_BOTH 0
#define MB_AXES_HORIZONTAL 1
#define MB_AXES_VERTICAL 2

#define MB_FIRST_PERSON_OWN_MOTION 0
#define MB_FIRST_PERSON_SHARP 1

#define MB_DEBUG_OFF 0
#define MB_DEBUG_VELOCITY 1
#define MB_DEBUG_TILES 2

namespace MotionBlurPass
{
	uint2 GetActiveSize()
	{
		return max(uint2(g_Resolution.zw), uint2(1, 1));
	}

	/** Keeps whichever of two blur vectors is longer. */
	void KeepLongest(float2 velocity, inout float2 longest, inout float longestLengthSq)
	{
		float lengthSq = dot(velocity, velocity);
		if (lengthSq > longestLengthSq) {
			longestLengthSq = lengthSq;
			longest = velocity;
		}
	}
}

#endif  // __MOTION_BLUR_COMMON_HLSLI__
