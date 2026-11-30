/**
 * Motion Blur - Neighbor Max Pass (Pass 2)
 *
 * Longest blur vector of each tile's 3x3 neighbourhood. Tiles are as wide as the longest blur, so
 * this covers every pixel that can smear into the tile. Diagonal neighbours only count when their
 * motion points towards the tile.
 */

#include "PostProcessing/MotionBlur/motionblur_common.hlsli"

Texture2D<float2> TexVertical : register(t0);         // [tiles x tiles] tile max
RWTexture2D<float2> RWTexNeighborMax : register(u0);  // [tiles x tiles]

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {
	if (any(DTid.xy >= g_Tiles.xy))
		return;

	int2 tileCount = int2(g_Tiles.xy);
	float2 longest = 0.0f;
	float longestLengthSq = 0.0f;

	[unroll] for (int y = -1; y <= 1; y++)
	{
		[unroll] for (int x = -1; x <= 1; x++)
		{
			int2 neighbor = int2(DTid.xy) + int2(x, y);
			if (any(neighbor < 0) || any(neighbor >= tileCount))
				continue;

			float2 velocity = TexVertical[neighbor];

			// Diagonal neighbours only reach this tile when they move towards it
			if (x != 0 && y != 0 && dot(velocity, float2(-x, -y)) <= 0.0f)
				continue;

			MotionBlurPass::KeepLongest(velocity, longest, longestLengthSq);
		}
	}

	RWTexNeighborMax[DTid.xy] = longest;
}
