/**
 * Motion Blur - Blur Pass (Pass 3)
 *
 * Scatter-as-gather reconstruction filter (McGuire et al. 2012, Jimenez 2014): each pixel gathers
 * mirrored sample pairs along its neighbourhood's dominant motion and, for every other pair, its
 * own motion. Depth and spread comparisons let a moving foreground smear over the background while
 * a still foreground stays sharp, and the mirror filter rebuilds background hidden behind it.
 */

#include "Common/SharedData.hlsli"
#include "PostProcessing/MotionBlur/motionblur_common.hlsli"

Texture2D<float4> TexColor : register(t0);        // Color buffer
Texture2D<float2> TexVelocity : register(t1);     // Blur vectors (pixels)
Texture2D<float2> TexNeighborMax : register(t2);  // Neighbourhood max blur vector per tile
Texture2D<float> TexDepth : register(t3);         // Depth buffer
RWTexture2D<float4> RWTexOut : register(u0);      // Output

SamplerState LinearSampler : register(s0);

#define MB_SOFTZ_GAME_UNITS 1.0f

// Depth comparison - returns (sample behind centre, sample in front of centre) weights
float2 DepthCmp(float centerDepth, float sampleDepth, float depthScale)
{
	return saturate(0.5f + float2(depthScale, -depthScale) * (sampleDepth - centerDepth));
}

// Spread comparison - whether a blur of the given lengths reaches this far
float2 SpreadCmp(float offsetLen, float2 spreadLen, float pixelToSampleUnitsScale)
{
	return saturate(pixelToSampleUnitsScale * spreadLen - max(offsetLen - 1.0f, 0.0f));
}

float InterleavedGradientNoise(float2 position)
{
	return frac(52.9829189f * frac(dot(position, float2(0.06711056f, 0.00583715f))));
}

[numthreads(8, 8, 1)] void main(uint3 DTid : SV_DispatchThreadID) {
	uint2 activeSize = MotionBlurPass::GetActiveSize();
	if (any(DTid.xy >= activeSize))
		return;

	uint2 pixelPos = DTid.xy;
	float4 centerColor = TexColor[pixelPos];

	uint2 tile = min(pixelPos / max(g_Modes.w, 1u), g_Tiles.xy - 1);
	float2 neighborMaxVelocity = TexNeighborMax[tile];
	float blurLength = length(neighborMaxVelocity);

	// Skip if nothing in reach moves
	if (blurLength < 0.5f) {
		RWTexOut[pixelPos] = centerColor;
		return;
	}

	float centerDepth = SharedData::GetScreenDepth(TexDepth[pixelPos]);
	float2 centerVelocity = TexVelocity[pixelPos];
	float centerVelocityLen = length(centerVelocity);

	float2 neighborDir = neighborMaxVelocity / blurLength;
	float2 centerDir = centerVelocityLen > 0.5f ? centerVelocity / centerVelocityLen : neighborDir;

	uint sampleCount = clamp(g_Tiles.z, 2u, 64u) & ~1u;
	uint halfSampleCount = sampleCount / 2u;
	float pixelToSampleUnitsScale = float(halfSampleCount) / blurLength;

	// Per-pixel jitter of half a step hides the sample banding
	float jitter = InterleavedGradientNoise(float2(pixelPos)) - 0.5f;

	float2 minCoord = 0.5f;
	float2 maxCoord = float2(activeSize) - 0.5f;
	float2 invTextureSize = 1.0f / g_Resolution.xy;
	float2 centerCoord = float2(pixelPos) + 0.5f;

	float4 sum = 0.0f;
	for (uint i = 0; i < halfSampleCount; i++) {
		// Alternate between the dominant neighbourhood direction and the pixel's own
		float2 blurDir = (i & 1u) ? centerDir : neighborDir;

		float t = saturate((float(i) + 0.5f + jitter) / float(halfSampleCount));
		float offset = t * blurLength;
		float offsetLen = t * float(halfSampleCount);

		float2 coordFwd = clamp(centerCoord + blurDir * offset, minCoord, maxCoord);
		float2 coordBck = clamp(centerCoord - blurDir * offset, minCoord, maxCoord);
		uint2 texelFwd = uint2(coordFwd);
		uint2 texelBck = uint2(coordBck);

		float sampleDepthFwd = SharedData::GetScreenDepth(TexDepth[texelFwd]);
		float sampleDepthBck = SharedData::GetScreenDepth(TexDepth[texelBck]);
		float sampleVelocityLenFwd = length(TexVelocity[texelFwd]);
		float sampleVelocityLenBck = length(TexVelocity[texelBck]);

		float weightFwd = dot(DepthCmp(centerDepth, sampleDepthFwd, MB_SOFTZ_GAME_UNITS),
			SpreadCmp(offsetLen, float2(centerVelocityLen, sampleVelocityLenFwd), pixelToSampleUnitsScale));
		float weightBck = dot(DepthCmp(centerDepth, sampleDepthBck, MB_SOFTZ_GAME_UNITS),
			SpreadCmp(offsetLen, float2(centerVelocityLen, sampleVelocityLenBck), pixelToSampleUnitsScale));

		// Mirror filter: where one tap of the pair is hidden behind a moving foreground, borrow the
		// other tap's weight so the background behind the smear is reconstructed
		bool2 mirror = bool2(sampleDepthFwd > sampleDepthBck, sampleVelocityLenBck > sampleVelocityLenFwd);
		weightFwd = all(mirror) ? weightBck : weightFwd;
		weightBck = any(mirror) ? weightBck : weightFwd;

		float3 sampleColorFwd = TexColor.SampleLevel(LinearSampler, coordFwd * invTextureSize, 0).rgb;
		float3 sampleColorBck = TexColor.SampleLevel(LinearSampler, coordBck * invTextureSize, 0).rgb;

		sum += weightFwd * float4(sampleColorFwd, 1.0f);
		sum += weightBck * float4(sampleColorBck, 1.0f);
	}

	sum *= 1.0f / float(sampleCount);

	// Whatever the samples did not cover keeps the pixel's own colour
	RWTexOut[pixelPos] = float4(sum.rgb + (1.0f - sum.w) * centerColor.rgb, centerColor.a);
}
