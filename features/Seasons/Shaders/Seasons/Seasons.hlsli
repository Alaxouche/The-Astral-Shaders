// Seasons: green foliage follows the in-game calendar (src/Features/Seasons.cpp computes the season amounts).
//
// Works on hue and saturation only, so it behaves the same in gamma, linear-lighting and TruePBR material space.
// Only greens are touched: already-autumnal leaves (aspens of the Rift), tundra grass, bark and flowers keep their
// colour. Blue-green conifer needles take a fraction of the change. A coarse world-space noise, hashed on integer
// cells so it stays fixed to the world, shifts each grove's timing and autumn colour.

#ifndef SEASONS_HLSLI
#define SEASONS_HLSLI

#include "Common/Color.hlsli"
#include "Common/SharedData.hlsli"

namespace Seasons
{
	// Mirrors the flags in Seasons.cpp.
	static const uint FlagTrees = 1u << 0;
	static const uint FlagTreeLOD = 1u << 1;
	static const uint FlagGrass = 1u << 2;

	bool IsActive(uint kind)
	{
		return (SharedData::seasonsSettings.Flags & kind) != 0 && any(SharedData::seasonsSettings.Amounts > 0) && !SharedData::InInterior;
	}

	float CellHash(int2 cell)
	{
		uint h = asuint(cell.x) * 0x8da6b343u ^ asuint(cell.y) * 0xd8163841u;
		h ^= h >> 15;
		h *= 0x2c1b3c6du;
		h ^= h >> 12;
		h *= 0x297a2d39u;
		h ^= h >> 15;
		return (h & 0xffffffu) / 16777216.0;
	}

	// Smooth value noise, 0 to 1, one lattice cell per unit of p.
	float ValueNoise(float2 p)
	{
		float2 i = floor(p);
		float2 f = p - i;
		f = f * f * (3 - 2 * f);
		int2 c = int2(i);
		float a = CellHash(c);
		float b = CellHash(c + int2(1, 0));
		float d = CellHash(c + int2(0, 1));
		float e = CellHash(c + int2(1, 1));
		return lerp(lerp(a, b, f.x), lerp(d, e, f.x), f.y);
	}

	// A season amount pushed earlier or later by a grove's timing (0 late, 1 early); full amounts stay full.
	float Stagger(float amount, float timing)
	{
		return saturate((amount - 0.35 * (1 - timing)) / 0.65);
	}

	/**
	 * Shifts a foliage colour toward the current season.
	 * @param color Albedo in any working space (only hue and saturation change; value is scaled gently).
	 * @param positionWS Absolute world position (camera-relative + CameraPosAdjust).
	 * @param grass True for grass: ripens to straw instead of turning red, and has no evergreen guard.
	 */
	static const uint SeasonsKeepConifersFlag = 1u << 3;  // Mirrors kFlagKeepConifers in Seasons.cpp

	void ApplyFoliage(inout float3 color, float3 positionWS, bool grass)
	{
		float3 hsv = Color::RGBtoHSV(max(color, 0));
		// Greens only: yellow-green (0.17) to cyan-green (0.45), and only with some colour to them.
		float green = smoothstep(0.11, 0.17, hsv.x) * (1 - smoothstep(0.42, 0.5, hsv.x)) * smoothstep(0.08, 0.2, hsv.y);
		[branch] if (green <= 0) return;
		// Evergreen guard, only with Keep Conifers Green: conifer needles are bluer than broadleaves and keep most of
		// their colour. Tagged conifer statics are already skipped by the draw flag; this covers LOD trees.
		const bool keepConifers = (SharedData::seasonsSettings.Flags & SeasonsKeepConifersFlag) != 0;
		float deciduous = grass || !keepConifers ? 1 : lerp(1, 0.3, smoothstep(0.34, 0.42, hsv.x));

		float4 amounts = SharedData::seasonsSettings.Amounts;
		float2 p = positionWS.xy * SharedData::seasonsSettings.InvPatchSize;
		float timing = ValueNoise(p);
		float palette = ValueNoise(p * 2.37 + 19.1);

		float3 target = hsv;
		// Spring: fresher, slightly yellower greens.
		target.x = lerp(target.x, min(target.x, 0.24), 0.4 * amounts.x);
		target.y = target.y * (1 + 0.15 * amounts.x);
		// Late summer: grass ripens a little toward yellow-green, leaves dull a little.
		float dry = Stagger(amounts.y, timing) * (grass ? 1 : 0.35);
		target.x = lerp(target.x, 0.17, 0.35 * dry);
		target.y = target.y * (1 - 0.1 * dry);
		// Autumn: leaves turn golden orange to deep orange to red by grove, centred on orange (hue ~0.06). Grass and
		// undergrowth turn orange-gold to russet by patch and gain saturation, never lose it: desaturated turf reads
		// grey (and Snow Cover tints it on top).
		float autumn = Stagger(amounts.z, timing);
		float autumnHue = grass ? lerp(0.1, 0.05, palette) : lerp(0.1, 0.02, smoothstep(0.0, 1.0, palette));
		target.x = lerp(target.x, autumnHue, autumn);
		target.y = lerp(target.y, max(target.y, grass ? 0.7 : 0.85), autumn * (grass ? 0.85 : 1.0));
		target.z = target.z * (1 + (grass ? 0.05 : 0.12) * autumn);
		// Winter: dormant, desaturated browns on leaves; grass only dulls, it does not darken.
		float winter = Stagger(amounts.w, timing);
		target.x = lerp(target.x, grass ? 0.12 : 0.075, winter * (grass ? 0.6 : 1.0));
		target.y = lerp(target.y, target.y * (grass ? 0.8 : 0.45), winter);
		target.z = target.z * (1 - (grass ? 0.0 : 0.25) * winter);

		color = lerp(color, Color::HSVtoRGB(saturate(target.xyz) * float3(1, 1, 0) + float3(0, 0, max(target.z, 0))), green * deciduous);
	}
}

#endif  // SEASONS_HLSLI
