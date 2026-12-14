#ifndef __RAIN_RUNOFF_HLSLI__
#define __RAIN_RUNOFF_HLSLI__

#include "Common/Random.hlsli"
#include "Common/SharedData.hlsli"
#include "RainRunoff/Common.hlsli"

// Rain Runoff for the Lighting shader's landscape: the water the simulation (RainRunoffCS.hlsl) holds on the
// ground under this pixel. Bound at PS t115 by RainRunoff::Prepass; t115 is otherwise a compute-only slot
// (Physical Sky's cloud cube for View Atmosphere).
namespace RainRunoff
{
	// x standing water depth in units (none on slopes), or where none stands minus the share of fallen leaves the
	// water swept away; yz flow in units per second, w ground wetness 0 to 1; wrapped around the world like the simulation
	Texture2D<float4> Surface : register(t115);

	// Texels of fade at the window edge, where the simulation stops.
	static const float EdgeFade = 32.0;
	// The simulation's 32-unit texels would draw wet ground with straight, blocky borders; the lookup position is
	// pushed about by a smooth two-octave noise this wide (units) and this strong (texels), so the borders wander
	// like water soaking into soil. Value noise on world coordinates is smooth at this scale and does not shimmer.
	static const float EdgeWarpScale = 1.0 / 160.0;
	static const float EdgeWarpTexels = 0.9;

	float2 EdgeWarp(float2 worldXY)
	{
		const float2 p = worldXY * EdgeWarpScale;
		const float2 coarse = float2(Random::ValueNoise2D(p), Random::ValueNoise2D(p + 17.31));
		const float2 fine = float2(Random::ValueNoise2D(p * 2.7 + 5.13), Random::ValueNoise2D(p * 2.7 + 41.7));
		return ((coarse - 0.5) * 1.4 + (fine - 0.5) * 0.6) * EdgeWarpTexels;
	}

	/**
	 * Runoff at a world position: x standing water 0 to 1, y ground wetness 0 to 1, zw flow in units per second
	 * scaled by the Flow Ripples setting.
	 * Zero outside the simulated window and while the simulation is off.
	 */
	float4 Sample(float3 worldPosition)
	{
		if (SharedData::rainRunoffSettings.Enabled == 0)
			return 0.0;

		const float2 coords = worldPosition.xy / TexelSize - 0.5 + EdgeWarp(worldPosition.xy);
		const float2 cornerCoords = floor(coords);
		const int2 corner = int2(cornerCoords);
		const int2 offset = corner - SharedData::rainRunoffSettings.Origin;
		if (any(offset < 0) || any(offset >= GridSize - 1))
			return 0.0;

		const float2 f = coords - cornerCoords;
		const int mask = GridSize - 1;
		float4 s00 = Surface.Load(int3(corner & mask, 0));
		float4 s10 = Surface.Load(int3((corner + int2(1, 0)) & mask, 0));
		float4 s01 = Surface.Load(int3((corner + int2(0, 1)) & mask, 0));
		float4 s11 = Surface.Load(int3((corner + int2(1, 1)) & mask, 0));
		// x is negative where no water stands (the swept leaf share): only the water depth may blend
		s00.x = max(s00.x, 0.0);
		s10.x = max(s10.x, 0.0);
		s01.x = max(s01.x, 0.0);
		s11.x = max(s11.x, 0.0);
		const float4 s = lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);

		const int2 edge = min(offset, GridSize - 2 - offset);
		const float fade = smoothstep(0.0, EdgeFade, float(min(edge.x, edge.y)));

		const float water = smoothstep(SharedData::rainRunoffSettings.DepthStart, SharedData::rainRunoffSettings.DepthFull, s.x);
		const float damp = saturate(s.w) * SharedData::rainRunoffSettings.DampStrength;
		// Fade eases everything out over the seconds before the simulation sleeps
		return float4(water, damp, s.yz * SharedData::rainRunoffSettings.FlowStrength) * fade * SharedData::rainRunoffSettings.Fade;
	}

	/**
	 * Share of the fallen leaves the water carried off or covers here, 0 to 1 (Surface Weather leaf litter).
	 * Zero outside the simulated window and while the simulation is off.
	 */
	float SampleSwept(float3 worldPosition)
	{
		if (SharedData::rainRunoffSettings.Enabled == 0)
			return 0.0;

		const float2 coords = worldPosition.xy / TexelSize - 0.5 + EdgeWarp(worldPosition.xy);
		const float2 cornerCoords = floor(coords);
		const int2 corner = int2(cornerCoords);
		const int2 offset = corner - SharedData::rainRunoffSettings.Origin;
		if (any(offset < 0) || any(offset >= GridSize - 1))
			return 0.0;

		// per texel first, so a puddle next to swept ground does not cancel against it in the blend
		const float2 f = coords - cornerCoords;
		const int mask = GridSize - 1;
		const float depthFull = max(SharedData::rainRunoffSettings.DepthFull, 1e-3);
		float4 x;
		x.x = Surface.Load(int3(corner & mask, 0)).x;
		x.y = Surface.Load(int3((corner + int2(1, 0)) & mask, 0)).x;
		x.z = Surface.Load(int3((corner + int2(0, 1)) & mask, 0)).x;
		x.w = Surface.Load(int3((corner + int2(1, 1)) & mask, 0)).x;
		const float4 swept = x > 0.0 ? saturate(x / depthFull) : saturate(-x);
		const float s = lerp(lerp(swept.x, swept.y, f.x), lerp(swept.z, swept.w, f.x), f.y);

		const int2 edge = min(offset, GridSize - 2 - offset);
		return s * smoothstep(0.0, EdgeFade, float(min(edge.x, edge.y))) * SharedData::rainRunoffSettings.Fade;
	}
}

#endif  // __RAIN_RUNOFF_HLSLI__
