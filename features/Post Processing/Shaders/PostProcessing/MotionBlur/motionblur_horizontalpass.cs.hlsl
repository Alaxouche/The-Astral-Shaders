/**
 * Motion Blur - Horizontal Tile Max Pass (Pass 1a)
 *
 * Reduces each row of every tile to its longest blur vector: [width x height] to [tiles x height].
 * First stage of the separable tile max.
 */

#include "PostProcessing/MotionBlur/motionblur_common.hlsli"

Texture2D<float2> TexVelocity : register(t0);        // Blur vectors (pixels)
RWTexture2D<float2> RWTexHorizontal : register(u0);  // [tiles x height]

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {
	uint2 activeSize = MotionBlurPass::GetActiveSize();
	if (DTid.x >= g_Tiles.x || DTid.y >= activeSize.y)
		return;

	uint xStart = DTid.x * g_Modes.w;
	uint xEnd = min(xStart + g_Modes.w, activeSize.x);

	float2 longest = 0.0f;
	float longestLengthSq = 0.0f;
	for (uint x = xStart; x < xEnd; x++)
		MotionBlurPass::KeepLongest(TexVelocity[uint2(x, DTid.y)], longest, longestLengthSq);

	RWTexHorizontal[DTid.xy] = longest;
}
