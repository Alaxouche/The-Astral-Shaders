// Rain Runoff simulation (src/Features/RainRunoff.cpp): shallow water over the terrain around the player,
// with the virtual pipes model (O'Brien and Hodgins 1995, Mei et al. 2007). Each texel is a 32-unit column
// of ground holding a water depth and a soil moisture; four outflow pipes carry water towards neighbours whose
// water surface is lower.
//
// Rain soaks into the soil first (Horton infiltration: dry soil drinks fast, saturated soil slowly), so a light
// shower only wets the ground and runoff starts once the soil is full or the rain is heavier than the soil can
// take. The excess runs downhill, slower in thin films (Manning), and gathers in the hollows; dry weather
// evaporates the water and dries the soil again.
//
// The grid wraps around the world (toroidal addressing): a texel always stands for the same world texel while
// it is inside the window, so the window follows the player without moving any data, and only the strips that
// enter the window are cleared.
//
// PASS 0 bakes the ground height, slope, rain exposure and sinks, and clears the texels new to the window.
// PASS 1 updates the outflow of every texel from the head difference to its neighbours.
// PASS 2 moves the water along those outflows, adds rain, takes infiltration and evaporation, and writes the
// surface the Lighting shader reads (RainRunoff.hlsli).

#include "Common/SharedData.hlsli"
#include "RainRunoff/Common.hlsli"

#define ICE_COVER_LAND_ONLY
#define ICE_COVER_LAND_VERTICES
#include "IceCover/IceCover.hlsli"

#if defined(SKYLIGHTING)
#	define SKYLIGHTING_PROBE_REGISTER t2
#	include "Skylighting/Skylighting.hlsli"
#endif

cbuffer RunoffParams : register(b0)
{
	int2 Origin;          // world texel of the window's low corner
	int2 PreviousOrigin;  // the same last frame, texels outside it are new
	float3 CameraPosition;
	float DeltaTime;         // seconds per substep
	float RainRate;          // depth units per second falling on open ground now
	float InfiltrationDry;   // depth units per second dry soil absorbs
	float InfiltrationWet;   // depth units per second saturated soil still drains
	float SoilCapacity;      // depth units of water the soil holds when saturated
	float SoilDryRate;       // depth units per second the soil loses in dry weather
	float Evaporation;       // depth units per second standing water loses in dry weather
	float Raining;           // 0 to 1, how much of the weather is rain now
	float InitialSoil;       // soil moisture 0 to 1 of texels new to the window
	float MaxDepth;          // deeper water overflows away
	float SpeedLimit;        // fastest flow, units per second, reached at FullSpeedDepth
	float Gravity;           // flux gained per second per unit of head difference
	float Friction;          // share of the flux lost per second
	uint Clear;              // 1: empty the whole window
	float DampDryRate;       // wetness lost per second once the water is gone
	float MaxPuddleSlope;    // steepest ground (rise over run) water stands on
	float pad;
};

// x ground height (Wall past the loaded land), y rain exposure 0 to 1, z 1 where real water swallows the runoff,
// w ground slope (rise over run)
RWTexture2D<float4> TerrainOut : register(u0);
Texture2D<float4> Terrain : register(t0);
Texture2D<float> WaterIn : register(t1);
// outflow towards +x, -x, +y, -y in depth units per second
StructuredBuffer<float4> FluxIn : register(t3);
SamplerState UnusedSampler : register(s0);

static const float Wall = 1.0e6;

// world texel this stored texel stands for, and whether its neighbours stand inside the window
int2 WorldTexel(uint2 stored)
{
	const int2 offset = (int2(stored) - Origin) & (RainRunoff::GridSize - 1);
	return Origin + offset;
}

uint Index(uint2 stored)
{
	return stored.y * RainRunoff::GridSize + stored.x;
}

uint2 Neighbour(uint2 stored, int2 step)
{
	return uint2(int2(stored) + step) & (RainRunoff::GridSize - 1);
}

bool InWindow(int2 world)
{
	const int2 offset = world - Origin;
	return all(offset >= 0) && all(offset < RainRunoff::GridSize);
}

#if PASS == 0

RWTexture2D<float> WaterOut : register(u1);
RWStructuredBuffer<float4> FluxOut : register(u2);
RWTexture2D<float> DampOut : register(u3);
RWTexture2D<float> SoilOut : register(u4);

// Terrain height on the alternating triangles the engine builds land from, from Ice Cover's land vertex map (t49).
// Mirrors IceCover::GetLandPlane, which is compiled out under ICE_COVER_LAND_ONLY, and reports no land while any
// corner's cell is unbuilt.
float GroundHeight(float2 position)
{
	const float2 local = position / IceCover::LandSpacing - float2(SharedData::iceCoverSettings.LandOrigin);
	const float2 corner = floor(local);
	const int2 texel = int2(corner);
	if (SharedData::iceCoverSettings.LandSize == 0 || any(texel < 0) || any(texel >= int(SharedData::iceCoverSettings.LandSize) - 1))
		return IceCover::NoLand;
	const float2 f = local - corner;
	const float h00 = IceCover::LoadVertex(texel).x;
	const float h10 = IceCover::LoadVertex(texel + int2(1, 0)).x;
	const float h01 = IceCover::LoadVertex(texel + int2(0, 1)).x;
	const float h11 = IceCover::LoadVertex(texel + int2(1, 1)).x;
	if (min(min(h00, h10), min(h01, h11)) <= IceCover::NoLand * 0.5)
		return IceCover::NoLand;
	if (((texel.x + texel.y) & 1) == 0) {
		if (f.x > f.y)
			return h00 + f.x * (h10 - h00) + f.y * (h11 - h10);
		return h00 + f.y * (h01 - h00) + f.x * (h11 - h01);
	}
	if (f.x + f.y <= 1.0)
		return h00 + f.x * (h10 - h00) + f.y * (h01 - h00);
	return h11 + (1.0 - f.x) * (h01 - h11) + (1.0 - f.y) * (h10 - h11);
}

[numthreads(8, 8, 1)] void main(uint2 stored : SV_DispatchThreadID)
{
	const int2 world = WorldTexel(stored);
	const float2 position = (float2(world) + 0.5) * RainRunoff::TexelSize;

	const float height = GroundHeight(position);
	const bool hasLand = height > IceCover::NoLand * 0.5;
	const float ground = hasLand ? height : Wall;

	// slope from the ground half a texel either side, so it describes this texel and not its neighbours
	float slope = 0.0;
	[branch] if (hasLand)
	{
		const float h = 0.5 * RainRunoff::TexelSize;
		const float hx0 = GroundHeight(position - float2(h, 0.0));
		const float hx1 = GroundHeight(position + float2(h, 0.0));
		const float hy0 = GroundHeight(position - float2(0.0, h));
		const float hy1 = GroundHeight(position + float2(0.0, h));
		if (min(min(hx0, hx1), min(hy0, hy1)) > IceCover::NoLand * 0.5)
			slope = length(float2(hx1 - hx0, hy1 - hy0)) / RainRunoff::TexelSize;
	}

	// placed water (rivers, ponds) and the sea swallow what runs into them
	const float placed = IceCover::GetPlacedWater(position, UnusedSampler);
	const bool sink = hasLand && (placed > ground - 4.0 || ground < SharedData::iceCoverSettings.SeaHeight);

	float exposure = hasLand ? 1.0 : 0.0;
#	if defined(SKYLIGHTING)
	[branch] if (hasLand)
	{
		// the sky seen from just above the ground: roofs, overhangs and dense canopy keep the rain off
		const float3 cameraRelative = float3(position, ground + 48.0) - CameraPosition;
		sh2 skylighting = Skylighting::Sample(cameraRelative, float3(0.0, 0.0, 1.0));
		exposure = smoothstep(0.15, 0.7, saturate(SphericalHarmonics::Unproject(skylighting, float3(0.0, 0.0, 1.0))));
	}
#	endif

	TerrainOut[stored] = float4(ground, exposure, sink ? 1.0 : 0.0, slope);

	const int2 previousOffset = world - PreviousOrigin;
	const bool fresh = any(previousOffset < 0) || any(previousOffset >= RainRunoff::GridSize);
	if (Clear != 0 || fresh || !hasLand) {
		WaterOut[stored] = 0.0;
		FluxOut[Index(stored)] = 0.0;
		DampOut[stored] = 0.0;
		// the soil of open ground has seen the same weather as the player's, sheltered soil stays as dry as it was
		SoilOut[stored] = hasLand ? InitialSoil * exposure : 0.0;
	}
}

#elif PASS == 1

RWStructuredBuffer<float4> FluxOut : register(u0);

[numthreads(8, 8, 1)] void main(uint2 stored : SV_DispatchThreadID)
{
	const int2 world = WorldTexel(stored);
	const float4 here = Terrain[stored];
	const float depth = WaterIn[stored];
	const uint index = Index(stored);

	if (here.x >= Wall || here.z > 0.5 || depth <= 0.0) {
		FluxOut[index] = 0.0;
		return;
	}

	const float head = here.x + depth;
	const int2 steps[4] = { int2(1, 0), int2(-1, 0), int2(0, 1), int2(0, -1) };
	const float keep = exp(-Friction * DeltaTime);
	float4 flux = FluxOut[index];
	[unroll] for (uint i = 0; i < 4; ++i)
	{
		float outflow = 0.0;
		if (InWindow(world + steps[i])) {
			const uint2 next = Neighbour(stored, steps[i]);
			const float nextGround = Terrain[next].x;
			if (nextGround < Wall) {
				const float drop = head - (nextGround + WaterIn[next]);
				outflow = max(0.0, flux[i] * keep + Gravity * DeltaTime * drop);
			}
		}
		flux[i] = outflow;
	}

	// a column cannot give more than it holds, nor move it faster than the ground lets it: thin films drag on the
	// ground and creep, deeper water runs up to the speed limit (Manning, speed grows with depth^2/3)
	const float total = (flux.x + flux.y + flux.z + flux.w) * DeltaTime;
	const float speed = SpeedLimit * pow(saturate(depth / RainRunoff::FullSpeedDepth), 2.0 / 3.0);
	const float limit = depth * saturate(speed * DeltaTime / RainRunoff::TexelSize);
	if (total > limit)
		flux *= limit / total;

	FluxOut[index] = flux;
}

#elif PASS == 2

RWTexture2D<float> WaterOut : register(u0);
RWTexture2D<float> DampOut : register(u1);
RWTexture2D<float4> SurfaceOut : register(u2);
RWTexture2D<float> SoilOut : register(u3);

[numthreads(8, 8, 1)] void main(uint2 stored : SV_DispatchThreadID)
{
	const int2 world = WorldTexel(stored);
	const float4 here = Terrain[stored];
	float depth = WaterOut[stored];
	float damp;
	float swept = RainRunoff::DecodeSwept(DampOut[stored], damp);
	float soil = SoilOut[stored];

	if (here.x >= Wall) {
		WaterOut[stored] = 0.0;
		DampOut[stored] = 0.0;
		SoilOut[stored] = 0.0;
		SurfaceOut[stored] = 0.0;
		return;
	}

	const float4 own = FluxIn[Index(stored)];
	// what the neighbours send this way: the right neighbour's -x pipe, the left one's +x pipe, and so on
	float4 incoming = 0.0;
	if (InWindow(world + int2(1, 0)))
		incoming.x = FluxIn[Index(Neighbour(stored, int2(1, 0)))].y;
	if (InWindow(world + int2(-1, 0)))
		incoming.y = FluxIn[Index(Neighbour(stored, int2(-1, 0)))].x;
	if (InWindow(world + int2(0, 1)))
		incoming.z = FluxIn[Index(Neighbour(stored, int2(0, 1)))].w;
	if (InWindow(world + int2(0, -1)))
		incoming.w = FluxIn[Index(Neighbour(stored, int2(0, -1)))].z;

	const float previousDepth = depth;
	depth += DeltaTime * (dot(incoming, 1.0) - dot(own, 1.0));
	// rain reaches the ground where the sky does: roofs, overhangs and dense canopy keep it off
	depth += RainRate * here.y * DeltaTime;

	// Horton infiltration: dry soil drinks fast, a saturated one only drains at the deep percolation rate
	const float dryness = 1.0 - soil;
	const float capacity = (InfiltrationWet + (InfiltrationDry - InfiltrationWet) * dryness * dryness) * DeltaTime;
	const float infiltrated = min(max(depth, 0.0), capacity);
	depth -= infiltrated;
	const float percolated = InfiltrationWet * soil * DeltaTime;
	const float dried = SoilDryRate * (1.0 - Raining) * DeltaTime;
	soil = saturate(soil + (infiltrated - percolated - dried) / max(SoilCapacity, 1e-4));

	// standing water evaporates once the rain stops
	depth -= Evaporation * (1.0 - Raining) * DeltaTime;
	depth = here.z > 0.5 ? 0.0 : clamp(depth, 0.0, MaxDepth);

	// a film of water wets the ground, which stays dark for a while after it is gone
	damp = max(damp - DampDryRate * (1.0 - Raining) * DeltaTime, saturate(depth / RainRunoff::DampDepth));

	// net flow through the column, in units per second: water moved across it over the water it moved in
	const float averageDepth = 0.5 * (previousDepth + depth);
	float2 velocity = 0.0;
	if (averageDepth > RainRunoff::MinFlowDepth) {
		velocity = float2((own.x - incoming.x) - (own.y - incoming.y), (own.z - incoming.z) - (own.w - incoming.w)) * 0.5;
		velocity *= RainRunoff::TexelSize / averageDepth;
		const float speed = length(velocity);
		if (speed > SpeedLimit)
			velocity *= SpeedLimit / speed;
	}

	// water stands only on gentle ground; on steeper slopes it is a running film that wets the ground
	const float standing = depth * (1.0 - smoothstep(0.5 * MaxPuddleSlope, MaxPuddleSlope, here.w));
	// saturated soil darkens a little on its own, after the water is gone
	const float soaked = 0.35 * smoothstep(0.6, 1.0, soil);

	// running water carries the fallen leaves off, and they drift back slowly once it is gone
	const float carry = saturate(length(velocity) / max(SpeedLimit * RainRunoff::SweepSpeedShare, 1e-3)) *
	                    smoothstep(RainRunoff::MinFlowDepth, RainRunoff::SweepDepth, averageDepth);
	swept = max(swept - RainRunoff::SweptRegrow * DeltaTime, carry);

	WaterOut[stored] = depth;
	DampOut[stored] = RainRunoff::EncodeSwept(swept, damp);
	SoilOut[stored] = soil;
	// x carries the standing water, or where there is none, minus the share of leaves swept away
	SurfaceOut[stored] = float4(standing > 1e-4 ? standing : -swept, velocity, max(damp, soaked));
}

#endif
