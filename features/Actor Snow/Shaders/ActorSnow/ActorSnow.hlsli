#ifndef __ACTOR_SNOW_HLSLI__
#define __ACTOR_SNOW_HLSLI__

// Actor Snow: a snow layer on actors, driven per draw by Permutation::ActorSnow
// (x amount, y pattern seed, z slush, w strength), written by src/Features/ActorSnow.cpp.
namespace ActorSnow
{
	// Fresh snow, linear sRGB; slush darkens it as it turns to water.
	static const float3 Albedo = float3(0.80, 0.83, 0.88);

	float Hash(float2 p)
	{
		p = frac(p * float2(443.897, 441.423));
		p += dot(p, p.yx + 19.19);
		return frac((p.x + p.y) * p.x);
	}

	float ValueNoise(float2 p)
	{
		float2 i = floor(p);
		float2 f = p - i;
		float2 u = f * f * (3.0 - 2.0 * f);
		float a = Hash(i);
		float b = Hash(i + float2(1, 0));
		float c = Hash(i + float2(0, 1));
		float d = Hash(i + float2(1, 1));
		return lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y);
	}

	/**
	 * Share of this pixel under snow. Snow lands on what faces the sky first and spreads down the
	 * slope as the amount grows; the noise lives in UV space so the pattern stays on the moving mesh.
	 * @param geometricNormal World-space vertex normal.
	 * @param shadingNormal World-space normal after the normal map.
	 */
	float GetCoverage(float3 geometricNormal, float3 shadingNormal, float2 uv, float4 snow)
	{
		float up = lerp(geometricNormal.z, shadingNormal.z, 0.35);
		float exposure = saturate((up - 0.1) / 0.75);
		float2 p = uv * 28.0 + snow.y * 61.0;
		float n = ValueNoise(p) * 0.65 + ValueNoise(p * 2.7) * 0.35;
		float settled = exposure * (0.55 + 0.45 * n);
		// Falls fast at first, so a light dusting already shows on shoulders and hoods, then spreads down.
		float bare = 1.0 - saturate(snow.x);
		float threshold = 0.92 * bare * sqrt(bare);
		return smoothstep(threshold, threshold + 0.12, settled) * snow.w;
	}
}

#endif  // __ACTOR_SNOW_HLSLI__
