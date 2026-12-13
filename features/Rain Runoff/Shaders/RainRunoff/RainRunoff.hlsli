#ifndef __RAIN_RUNOFF_HLSLI__
#define __RAIN_RUNOFF_HLSLI__

#include "Common/SharedData.hlsli"
#include "RainRunoff/Common.hlsli"

// Rain Runoff for the Lighting shader's landscape: the water the simulation (RainRunoffCS.hlsl) holds on the
// ground under this pixel. Bound at PS t115 by RainRunoff::Prepass; t115 is otherwise a compute-only slot
// (Physical Sky's cloud cube for View Atmosphere).
namespace RainRunoff
{
	// x standing water depth in units (none on slopes), yz flow in units per second, w ground wetness 0 to 1;
	// wrapped around the world like the simulation
	Texture2D<float4> Surface : register(t115);

	// Texels of fade at the window edge, where the simulation stops.
	static const float EdgeFade = 32.0;

	/**
	 * Runoff at a world position: x standing water 0 to 1, y ground wetness 0 to 1, zw flow in units per second
	 * scaled by the Flow Ripples setting.
	 * Zero outside the simulated window and while the simulation is off.
	 */
	float4 Sample(float3 worldPosition)
	{
		if (SharedData::rainRunoffSettings.Enabled == 0)
			return 0.0;

		const float2 coords = worldPosition.xy / TexelSize - 0.5;
		const float2 cornerCoords = floor(coords);
		const int2 corner = int2(cornerCoords);
		const int2 offset = corner - SharedData::rainRunoffSettings.Origin;
		if (any(offset < 0) || any(offset >= GridSize - 1))
			return 0.0;

		const float2 f = coords - cornerCoords;
		const int mask = GridSize - 1;
		const float4 s00 = Surface.Load(int3(corner & mask, 0));
		const float4 s10 = Surface.Load(int3((corner + int2(1, 0)) & mask, 0));
		const float4 s01 = Surface.Load(int3((corner + int2(0, 1)) & mask, 0));
		const float4 s11 = Surface.Load(int3((corner + int2(1, 1)) & mask, 0));
		const float4 s = lerp(lerp(s00, s10, f.x), lerp(s01, s11, f.x), f.y);

		const int2 edge = min(offset, GridSize - 2 - offset);
		const float fade = smoothstep(0.0, EdgeFade, float(min(edge.x, edge.y)));

		const float water = smoothstep(SharedData::rainRunoffSettings.DepthStart, SharedData::rainRunoffSettings.DepthFull, s.x);
		const float damp = saturate(s.w) * SharedData::rainRunoffSettings.DampStrength;
		return float4(water, damp, s.yz * SharedData::rainRunoffSettings.FlowStrength) * fade;
	}
}

#endif  // __RAIN_RUNOFF_HLSLI__
