// Seasonal particles: leaves, pollen, petals and seeds around the camera (src/Features/Seasons/SeasonsParticles.cpp).
//
// SeasonsParticlesCS spawns, moves and lights every particle once per frame, so lighting, shadow and fog cost one
// evaluation per particle instead of one per pixel. SeasonsParticlesVS builds a quad per particle (a tumbling leaf
// plane, or a camera-facing sprite) and SeasonsParticlesPS draws the procedural shape with a soft depth fade.

#ifndef SEASONS_PARTICLES_HLSLI
#define SEASONS_PARTICLES_HLSLI

namespace SeasonsParticles
{
	static const uint TypeLeaf = 0;
	static const uint TypePollen = 1;
	static const uint TypePetal = 2;
	static const uint TypeSeed = 3;
	// Dead conifer needles, which fall in pine woods where broadleaf trees would drop leaves.
	static const uint TypeNeedle = 4;

	// Particle flags, in Packed bits 28-31.
	static const uint FlagLanded = 1u << 0;

	// Mirror the frame flags in SeasonsParticles.cpp.
	static const uint FrameFlagFog = 1u << 0;
	static const uint FrameFlagSunShadow = 1u << 1;
	static const uint FrameFlagTrees = 1u << 2;

	// Mirrors Seasons::Particle.
	struct Particle
	{
		float3 Position;  // Absolute world position
		float Age;
		float3 Velocity;  // Units per second over the last step, for motion vectors
		float Lifetime;   // 0 = free slot
		float3 Color;     // Lit and fogged, working space before pre-exposure
		float Alpha;      // Spawn, death, distance and near-camera fades
		uint Packed;      // Albedo rgb8 in bits 0-23 (gamma space), type in 24-27, flags in 28-31
		uint Seed;
		float Spin;  // Tumble angle, radians
		float Size;  // Half-size of the quad, world units
	};

	// Mirrors Seasons::ParticleFrame.
	cbuffer ParticleFrame : register(b0)
	{
		float4 FogNearColor;
		float4 FogFarColor;
		float4 FogParams;
		float4 Wind[9];   // 3 x 3 samples around the camera: xy velocity (units/s), z gust 0-1
		float4 WindGrid;  // xy min corner (absolute), z 1 / spacing, w mean wind 0-1
		float4 TreeGrid;  // xy min corner of cell (0, 0) (absolute), z 1 / cell size, w cell size
		float4 Shares;    // Cumulative spawn shares: leaves, + pollen, + petals, + seeds
		float4 Params;    // x max distance, y size scale, z delta time, w time
		float4 Params2;   // x share of leaves spawned in the open, y rain 0-1, z autumn 0-1, w viewport height in pixels
		float4 Params3;   // x share of conifers among the trees around the player, yzw unused
		uint ActiveCount;
		uint SlotCount;
		uint FrameSeed;
		uint FrameFlags;
		float4 TreeCdf[64];    // Cumulative leaf spawn weight of the 256 tree cells, 0 to 1
		float4 TreeBaseZ[64];  // Mean trunk base height per tree cell (absolute)
		float4 TreeNeedle[64];  // Share of conifers per tree cell, 0 to 1: the share of its falling foliage that is needles
	};

	uint Mix(uint seed)
	{
		seed ^= seed >> 16;
		seed *= 0x7feb352du;
		seed ^= seed >> 15;
		seed *= 0x846ca68bu;
		seed ^= seed >> 16;
		return seed;
	}

	float Hash(uint seed)
	{
		return float(Mix(seed)) * (1.0 / 4294967296.0);
	}

	float Hash(uint seed, uint salt)
	{
		return Hash(seed * 0x9E3779B9u + salt * 0x85EBCA6Bu + 0x68E31DA4u);
	}

	uint GetType(uint packed)
	{
		return (packed >> 24) & 0xFu;
	}

	uint GetFlags(uint packed)
	{
		return packed >> 28;
	}

	float3 RotateAxisAngle(float3 v, float3 axis, float angle)
	{
		float s, c;
		sincos(angle, s, c);
		return v * c + cross(axis, v) * s + axis * dot(axis, v) * (1.0 - c);
	}

	/**
	 * Orientation of a leaf or petal: a random starting attitude tumbling about a mostly horizontal axis.
	 * @param tangent Across the leaf. @param bitangent Stem to tip. @param normal Face normal.
	 */
	void GetLeafFrame(uint seed, float spin, out float3 tangent, out float3 bitangent, out float3 normal)
	{
		float yaw = Hash(seed, 11) * 6.2831853;
		float tilt = 0.2 + 1.1 * Hash(seed, 12);
		float axisAngle = Hash(seed, 13) * 6.2831853;
		float3 axis = normalize(float3(cos(axisAngle), sin(axisAngle), Hash(seed, 14) - 0.5));
		float sy, cy, st, ct;
		sincos(yaw, sy, cy);
		sincos(tilt, st, ct);
		float3 t0 = float3(cy, sy, 0.0);
		float3 n0 = float3(-sy * st, cy * st, ct);
		float3 b0 = cross(n0, t0);
		tangent = RotateAxisAngle(t0, axis, spin);
		bitangent = RotateAxisAngle(b0, axis, spin);
		normal = cross(tangent, bitangent);
	}

	/** A leaf lying on the ground: flat, turned by its seed. */
	void GetLandedFrame(uint seed, out float3 tangent, out float3 bitangent, out float3 normal)
	{
		float s, c;
		sincos(Hash(seed, 11) * 6.2831853, s, c);
		tangent = float3(c, s, 0.0);
		bitangent = float3(-s, c, 0.0);
		normal = float3(0.0, 0.0, 1.0);
	}

	bool IsFlat(uint type)
	{
		return type == TypeLeaf || type == TypePetal || type == TypeNeedle;
	}
}

#endif  // SEASONS_PARTICLES_HLSLI
