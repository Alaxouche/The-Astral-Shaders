/**
 * Motion Blur - Vertical Tile Max Pass (Pass 1b)
 *
 * Reduces each tile column of the horizontal pass: [tiles x height] to [tiles x tiles], leaving the
 * longest blur vector of every tile.
 */

#include "PostProcessing/MotionBlur/motionblur_common.hlsli"

Texture2D<float2> TexHorizontal : register(t0);    // [tiles x height]
RWTexture2D<float2> RWTexVertical : register(u0);  // [tiles x tiles]

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {
	if (any(DTid.xy >= g_Tiles.xy))
		return;

	uint2 activeSize = MotionBlurPass::GetActiveSize();
	uint yStart = DTid.y * g_Modes.w;
	uint yEnd = min(yStart + g_Modes.w, activeSize.y);

	float2 longest = 0.0f;
	float longestLengthSq = 0.0f;
	for (uint y = yStart; y < yEnd; y++)
		MotionBlurPass::KeepLongest(TexHorizontal[uint2(DTid.x, y)], longest, longestLengthSq);

	RWTexVertical[DTid.xy] = longest;
}
