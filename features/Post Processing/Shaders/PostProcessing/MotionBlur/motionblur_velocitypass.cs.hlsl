/**
 * Motion Blur - Velocity Pass (Pass 0)
 *
 * Turns the engine motion vectors into blur vectors in output pixels, once per pixel, so the tile
 * reduction and the blur agree on the same velocities:
 * - motion source: the motion vector as is, minus the camera's share (objects only), or the
 *   camera's share alone, rebuilt from depth with the current and previous view-projection
 * - first-person model: its motion vectors come from the first-person camera, so they hold only
 *   its animation; it never takes the world camera's reprojection
 * - blur axes, strength and the blur length clamp
 *
 * Motion vectors (Common/MotionBlur.hlsli) are previous minus current screen UV, unjittered.
 */

#include "Common/SharedData.hlsli"
#include "PostProcessing/MotionBlur/motionblur_common.hlsli"

Texture2D<float4> TexMotionVector : register(t0);  // Engine motion vectors (render resolution when upscaling)
Texture2D<float> TexDepth : register(t1);          // Depth (output resolution)
RWTexture2D<float2> RWTexVelocity : register(u0);  // Blur vectors (pixels)

/** Screen motion (previous minus current UV) of a static point seen through this pixel. */
float2 GetCameraMotion(float2 screenUV, float rawDepth)
{
	float2 ndc = float2(screenUV.x * 2.0f - 1.0f, 1.0f - screenUV.y * 2.0f);
	float4 previousClip = mul(float4(ndc, rawDepth, 1.0f), g_ClipToPrevClip);
	if (previousClip.w <= 1e-6f)
		return 0.0f;
	float2 previousNdc = previousClip.xy / previousClip.w;
	return float2(-0.5f, 0.5f) * (ndc - previousNdc);
}

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {
	uint2 activeSize = MotionBlurPass::GetActiveSize();
	if (any(DTid.xy >= activeSize))
		return;

	// Motion vector texel covering this pixel
	uint2 motionDimensions;
	TexMotionVector.GetDimensions(motionDimensions.x, motionDimensions.y);
	float2 motionScale = max(g_VelocityParams.yz, 1e-3f);
	uint2 motionSourceSize = clamp(uint2(float2(activeSize) * motionScale + 0.5f), 1u, motionDimensions);
	uint2 motionPixel = min(uint2((float2(DTid.xy) + 0.5f) * motionScale), motionSourceSize - 1);
	float2 motion = TexMotionVector[motionPixel].xy;

	// Depth where that motion vector was rendered, so camera reprojection matches its surface
	uint2 depthPixel = min(uint2((float2(motionPixel) + 0.5f) / motionScale), activeSize - 1);
	float rawDepth = TexDepth[depthPixel];
	bool firstPerson = SharedData::GetScreenDepth(rawDepth) <= g_Params.y;

	float2 activeSizeF = float2(activeSize);
	float2 motionPixels;
	if (firstPerson) {
		bool still = g_Modes.z == MB_FIRST_PERSON_SHARP || g_Modes.x == MB_SOURCE_CAMERA;
		motionPixels = still ? 0.0f : motion * activeSizeF;
	} else if (g_Modes.x == MB_SOURCE_CAMERA_AND_OBJECTS) {
		motionPixels = motion * activeSizeF;
	} else {
		float2 cameraMotion = GetCameraMotion((float2(depthPixel) + 0.5f) / activeSizeF, rawDepth);
		if (g_Modes.x == MB_SOURCE_CAMERA) {
			motionPixels = cameraMotion * activeSizeF;
		} else {
			// Depth and motion are not rendered at the same resolution or jitter: drop the small
			// residue that leaves on static surfaces while the camera moves
			motionPixels = (motion - cameraMotion) * activeSizeF;
			float objectLength = length(motionPixels);
			motionPixels *= max(objectLength - g_Params.x, 0.0f) / max(objectLength, 1e-5f);
		}
	}

	float2 velocity = motionPixels * g_VelocityParams.x;

	[flatten] if (g_Modes.y == MB_AXES_HORIZONTAL)
		velocity.y = 0.0f;
	else if (g_Modes.y == MB_AXES_VERTICAL)
		velocity.x = 0.0f;

	float velocityLength = length(velocity);
	if (velocityLength > g_VelocityParams.w)
		velocity *= g_VelocityParams.w / velocityLength;

	RWTexVelocity[DTid.xy] = velocity;
}
