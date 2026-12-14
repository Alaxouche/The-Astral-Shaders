#ifndef __SURFACE_WEATHER_HLSLI__
#define __SURFACE_WEATHER_HLSLI__

#include "Common/ColorManagement.hlsli"
#include "Common/Random.hlsli"
#include "Common/SharedData.hlsli"

/**
 * Surface weather (Astral fork): what the sky leaves on the ground between storms.
 *  - Drying: once the rain stops, faces the sun reaches and open sky lose their water first; shade and
 *    canopy hold it. The global wetness only falls, so an exponent on it reorders the drying in place.
 *  - Morning frost: clear cold nights frost every face that sees the open sky (radiative cooling), and the
 *    morning sun melts the faces it reaches first.
 *  - Leaf litter: in autumn, fallen leaves gather on flat ground, thickest under the canopy; under conifers (Seasons
 *    tree grid) the litter is a mat of dead needles instead.
 * The CPU drives the three amounts (WetnessEffects::UpdateSurfaceWeather); each is 0 when off or indoors.
 */
namespace SurfaceWeather
{
	/** @brief How much of the sun a face receives, 0 to 1: its facing times the sun's height above the horizon. */
	float SunExposure(float3 normal, float skyVisibility)
	{
		const float3 sun = SharedData::DirLightDirection.xyz;
		const float facing = saturate(dot(normal, sun) * 0.75 + 0.25) * saturate(sun.z * 4.0);
		return saturate(skyVisibility) * facing;
	}

	/**
	 * @brief Reorders the global wetness while it falls after rain: exposed faces dry first, sheltered ones last.
	 * @param wetness Global wetness, 0 to 1.
	 * @param skyVisibility Share of the sky the surface sees (Skylighting), 0 to 1.
	 */
	float ApplyDrying(float wetness, float3 normal, float skyVisibility)
	{
		const float drying = SharedData::wetnessEffectsSettings.SurfaceDrying;
		[branch] if (drying <= 0.0 || wetness <= 0.0)
			return wetness;
		const float exponent = lerp(1.0, lerp(0.35, 3.0, SunExposure(normal, skyVisibility)), drying);
		return pow(saturate(wetness), exponent);
	}

#if defined(PSHADER)
	/**
	 * @brief Frost coverage, 0 to 1.
	 * @param positionWS Absolute world position (patchiness is world-fixed).
	 */
	float FrostCover(float3 positionWS, float3 normal, float skyVisibility)
	{
		const float frost = SharedData::wetnessEffectsSettings.SurfaceFrost;
		[branch] if (frost <= 0.0)
			return 0.0;
		const float openSky = saturate(skyVisibility * 1.5);
		const float amount = pow(frost, lerp(0.5, 3.0, SunExposure(normal, skyVisibility)));
		const float up = smoothstep(-0.1, 0.6, normal.z);
		const float patches = Random::perlinNoise(positionWS * 0.02) * 0.5 + 0.5;
		const float crystals = Random::perlinNoise(positionWS * 0.4) * 0.5 + 0.5;
		return saturate(amount * up * openSky * (0.55 + 0.6 * patches) - (1.0 - crystals) * 0.2);
	}

	/**
	 * @brief Dust settled in old ruins, 0 to 1: thick on floors and ledges, thinning up walls, in world-fixed drifts.
	 * @param positionWS Absolute world position.
	 */
	float DustCover(float3 positionWS, float3 normal)
	{
		const float dust = SharedData::wetnessEffectsSettings.SurfaceDust;
		[branch] if (dust <= 0.0)
			return 0.0;
		const float up = smoothstep(0.2, 0.85, normal.z);
		const float drifts = Random::perlinNoise(positionWS * 0.006) * 0.5 + 0.5;
		const float grain = Random::perlinNoise(positionWS * 0.15) * 0.5 + 0.5;
		return saturate(up * (0.25 + 0.75 * drifts) * (0.75 + 0.5 * grain) * 0.6 * dust);
	}

	/** @brief Dust albedo in the working space: pale grey-brown. */
	float3 DustAlbedo()
	{
		return Color::Albedo(ColorManagement::DiffuseToWorking(float3(0.52, 0.49, 0.44)));
	}

	static const float SootPlumeHeight = 450.0;  // how far above a fire the smoke still marks the stone
	static const float SootSpread = 0.6;         // plume widening per unit of height, as a share of the height

	/**
	 * @brief Soot over the nearest indoor fires, 0 to 1: a widening plume darkest straight above the flame, heaviest
	 * on ceilings and overhangs the smoke pools under, lighter on walls, none on floors.
	 * @param positionWS Absolute world position.
	 */
	float SootCover(float3 positionWS, float3 normal)
	{
		const float strength = SharedData::wetnessEffectsSettings.SurfaceSoot;
		const uint count = min(SharedData::wetnessEffectsSettings.FireCount, 8u);
		[branch] if (strength <= 0.0 || count == 0)
			return 0.0;
		float soot = 0.0;
		[loop] for (uint i = 0; i < count; ++i)
		{
			const float4 fire = SharedData::wetnessEffectsSettings.Fires[i];
			const float height = positionWS.z - fire.z;
			[branch] if (height < -fire.w * 0.25 || height > SootPlumeHeight)
				continue;
			const float plumeRadius = fire.w * 1.2 + max(height, 0.0) * SootSpread;
			const float across = length(positionWS.xy - fire.xy) / plumeRadius;
			const float plume = (1.0 - smoothstep(0.35, 1.0, across)) * (1.0 - smoothstep(SootPlumeHeight * 0.4, SootPlumeHeight, height));
			soot = max(soot, plume);
		}
		const float facing = lerp(0.55, 1.0, saturate(-normal.z)) * (1.0 - smoothstep(0.3, 0.8, normal.z));
		const float streaks = Random::perlinNoise(positionWS * float3(0.05, 0.05, 0.012)) * 0.5 + 0.5;
		return saturate(soot * facing * (0.6 + 0.6 * streaks) * strength * 0.8);
	}

	/** @brief Frost albedo in the working space: pale blue-white rime. */
	float3 FrostAlbedo()
	{
		return Color::Albedo(ColorManagement::DiffuseToWorking(float3(0.82, 0.86, 0.9)));
	}

	/**
	 * @brief Conifer share of the trees around a ground point, 0 to 1, from the Seasons tree grid (16 cells of 512
	 * units around the player). Bilinear across cells so needle carpets fade out at the edge of a pine wood; past the
	 * grid the nearest edge cells hold. 0 when Seasons has not scanned any trees.
	 */
	float ConiferShare(float2 positionXY)
	{
		const float4 grid = SharedData::seasonsSettings.TreeGrid;
		[branch] if (grid.w <= 0.0)
			return 0.0;
		const float2 c = clamp((positionXY - grid.xy) * grid.z - 0.5, 0.0, 15.0);
		const uint2 a = uint2(c);
		const uint2 b = min(a + 1u, 15u);
		const float2 f = c - float2(a);
		const uint i00 = a.y * 16u + a.x, i10 = a.y * 16u + b.x, i01 = b.y * 16u + a.x, i11 = b.y * 16u + b.x;
		const float4 cells = float4(
			SharedData::seasonsSettings.TreeNeedle[i00 >> 2][i00 & 3u],
			SharedData::seasonsSettings.TreeNeedle[i10 >> 2][i10 & 3u],
			SharedData::seasonsSettings.TreeNeedle[i01 >> 2][i01 & 3u],
			SharedData::seasonsSettings.TreeNeedle[i11 >> 2][i11 & 3u]);
		return lerp(lerp(cells.x, cells.y, f.x), lerp(cells.z, cells.w, f.x), f.y);
	}

	/**
	 * @brief Dead-needle duff under conifers: a rust-brown mat with single needles scattered on top.
	 * @param p Ground position in needle cells (world-fixed, so needles never swim).
	 * @return Needle-mat coverage, 0 to 1; needleAlbedo gets the mat and needle colour (gamma, not yet converted).
	 */
	float NeedleMat(float2 positionXY, float density, out float3 needleAlbedo)
	{
		static const float NeedleCell = 3.5;  // One needle per cell: pine needles are 5 to 10 cm
		static const float3 Duff = float3(0.34, 0.2, 0.1);
		static const float3 Needles[3] = {
			float3(0.62, 0.36, 0.14),  // fresh rust
			float3(0.48, 0.28, 0.12),  // brown
			float3(0.4, 0.33, 0.24)    // old, greyed
		};
		const float mat = saturate(density * 1.8);
		needleAlbedo = Duff * lerp(0.85, 1.1, Random::perlinNoise(float3(positionXY * 0.05, 3.7)) * 0.5 + 0.5);
		float strands = 0.0;
		// Two rotated, offset needle grids: one grid alone reads as a lattice.
		[loop] for (uint layer = 0; layer < 2; layer++)
		{
			float s, co;
			sincos(layer * 1.13 + 0.4, s, co);
			const float2 q = float2(positionXY.x * co - positionXY.y * s, positionXY.x * s + positionXY.y * co) / NeedleCell + layer * 0.37;
			const float aa = max(length(fwidth(q)) * 1.5, 1e-3);
			const float2 cell = floor(q);
			const uint2 h = Random::pcg2d(uint2(int2(cell) + 0x8000 + int(layer) * 0x1357));
			const float4 r = float4(h & 0xFFFFu, h >> 16) / 65535.0;
			[branch] if (r.x > density)
				continue;
			float ds, dc;
			sincos(r.w * 6.2831853, ds, dc);
			const float2 d = q - (cell + 0.5 + (r.yz - 0.5) * 0.15);
			const float along = abs(d.x * dc + d.y * ds);
			const float across = abs(d.y * dc - d.x * ds);
			// A needle fills most of its cell lengthwise and is a hair wide; far away it averages into the mat.
			const float needle = saturate((0.45 - along) / aa + 0.5) * saturate((0.035 - across) / aa + 0.5);
			needleAlbedo = lerp(needleAlbedo, Needles[(h.x >> 7) % 3u] * lerp(0.85, 1.15, frac(r.w * 5.17)), needle);
			strands = max(strands, needle);
		}
		return max(mat, strands * density);
	}

	/**
	 * @brief Fallen-leaf coverage on the ground, 0 to 1, and the leaf colour under it.
	 * @param positionWS Absolute world position; leaves sit on a world-fixed grid so they never swim.
	 * @param viewDistance Camera distance: far away the single leaves become their average tint.
	 */
	float LeafLitter(float3 positionWS, float3 normal, float skyVisibility, float viewDistance, out float3 leafAlbedo)
	{
		static const float3 Palette[4] = {
			float3(0.75, 0.55, 0.12),  // yellow
			float3(0.70, 0.32, 0.08),  // orange
			float3(0.55, 0.14, 0.06),  // red
			float3(0.36, 0.22, 0.12)   // brown
		};
		static const float CellSize = 9.0;

		leafAlbedo = 0.0;
		const float litter = SharedData::wetnessEffectsSettings.SurfaceLeafLitter;
		[branch] if (litter <= 0.0)
			return 0.0;

		// Leaves gather under the canopy and on flat ground; open fields only get a dusting
		const float flat = smoothstep(0.55, 0.85, normal.z);
		const float canopy = 1.0 - saturate(skyVisibility);
		const float patch = Random::perlinNoise(positionWS * 0.004) * 0.5 + 0.5;
		const float density = saturate(litter * flat * saturate(0.15 + canopy * 1.2) * smoothstep(0.25, 0.75, patch));
		[branch] if (density <= 0.01)
			return 0.0;

		// Under conifers the litter is dead needles instead of broad leaves.
		const float conifers = ConiferShare(positionWS.xy);
		const float3 averageAlbedo = Color::Albedo(ColorManagement::DiffuseToWorking(lerp(float3(0.5, 0.3, 0.1), float3(0.4, 0.23, 0.11), conifers)));
		const float averageCover = density * lerp(0.55, 0.9, conifers);
		const float far = smoothstep(1500.0, 2500.0, viewDistance);
		[branch] if (far >= 1.0)
		{
			leafAlbedo = averageAlbedo;
			return averageCover;
		}

		// One leaf per grid cell at most; a leaf reaches into its neighbours, so the 3x3 around the pixel is tested
		const float2 p = positionWS.xy / CellSize;
		const float2 cell = floor(p);
		const float aa = max(length(fwidth(p)) * 1.5, 1e-3);
		float cover = 0.0;
		float3 albedo = 0.0;
		[unroll] for (int y = -1; y <= 1; y++)
		{
			[unroll] for (int x = -1; x <= 1; x++)
			{
				const float2 c = cell + float2(x, y);
				const uint2 h = Random::pcg2d(uint2(int2(c) + 0x8000));
				const float4 r = float4(h & 0xFFFFu, h >> 16) / 65535.0;
				if (r.x > density * (1.0 - conifers))
					continue;
				const float2 centre = c + 0.5 + (r.yz - 0.5) * 0.6;
				float s, co;
				sincos(r.w * 6.2831853, s, co);
				const float2 d = p - centre;
				const float2 q = float2(d.x * co + d.y * s, d.y * co - d.x * s);
				// Pointed ellipse: narrower toward both tips
				const float width = 0.2 * (1.0 - 0.55 * abs(q.x / 0.5));
				const float shape = 1.0 - max(abs(q.x) / 0.5, abs(q.y) / max(width, 1e-3));
				const float leaf = saturate(shape / aa + 0.5);
				const uint pick = (h.x >> 5) & 3u;
				const float vein = 1.0 - 0.25 * saturate(1.0 - abs(q.y) / (aa * 0.02 + 0.015));
				const float3 tint = Palette[pick] * lerp(0.8, 1.15, frac(r.w * 7.31)) * vein;
				albedo = lerp(albedo, tint, leaf);
				cover = max(cover, leaf);
			}
		}
		[branch] if (conifers > 0.01)
		{
			float3 needleAlbedo;
			const float needleCover = NeedleMat(positionWS.xy, density * conifers, needleAlbedo);
			// Leaves lie on top of the needle mat where both trees grow.
			albedo = lerp(needleAlbedo, albedo, cover);
			cover = max(cover, needleCover);
		}
		leafAlbedo = lerp(Color::Albedo(ColorManagement::DiffuseToWorking(albedo)), averageAlbedo, far);
		return lerp(cover, averageCover, far);
	}

	/**
	 * @brief Moss and lichen on rock and old stone (exteriors). Moss takes the tops and north faces (+Y is north) in
	 * shade, under trees and low down; lichen crusts take exposed faces and the high mountains.
	 * @param altitude Absolute world height: lichen replaces moss from about 4000 units up to 20000.
	 * @return x moss cover, y lichen cover, 0 to 1; mossAlbedo and lichenAlbedo in the working space.
	 */
	float2 StoneGrowth(float3 positionWS, float3 normal, float skyVisibility, float viewDistance, out float3 mossAlbedo, out float3 lichenAlbedo)
	{
		mossAlbedo = 0.0;
		lichenAlbedo = 0.0;
		const float moss = SharedData::wetnessEffectsSettings.SurfaceMoss;
		const float lichen = SharedData::wetnessEffectsSettings.SurfaceLichen;
		const float highland = saturate((positionWS.z - 4000.0) / 16000.0);
		const float shade = 1.0 - saturate(skyVisibility);

		// Large patches with ragged edges; fine noise fades out where it would alias
		const float patch = Random::perlinNoise(positionWS * 0.006) * 0.5 + 0.5;
		const float detailFade = 1.0 - smoothstep(1500.0, 3000.0, viewDistance);
		const float detail = Random::perlinNoise(positionWS * 0.05 + 11.3) * 0.5 + 0.5;
		const float edge = lerp(0.5, detail, detailFade);

		float2 cover = 0.0;
		[branch] if (moss > 0.0)
		{
			const float facing = saturate(normal.z * 0.7 + saturate(normal.y) * 0.6 - 0.05);
			const float damp = lerp(0.35, 1.0, shade) * (1.0 - 0.85 * highland);
			const float growth = patch * 0.65 + edge * 0.35 + facing * damp * 0.55 - 0.45;
			cover.x = saturate(smoothstep(0.2, 0.45, growth) * moss * damp * saturate(facing * 2.0));
			const float3 mossColor = lerp(float3(0.13, 0.2, 0.06), float3(0.3, 0.35, 0.1), edge);
			mossAlbedo = Color::Albedo(ColorManagement::DiffuseToWorking(mossColor));
		}
		[branch] if (lichen > 0.0)
		{
			// Crusts: blotches a hand wide, more on open faces and up high; far away they average to a light dusting
			const float exposed = lerp(0.45, 1.0, saturate(skyVisibility)) * saturate(normal.z + 0.7);
			const float spots = Random::perlinNoise(positionWS * 0.12 + 37.1) * 0.5 + 0.5;
			const float crust = lerp(smoothstep(0.6, 0.68, spots + patch * 0.2 - 0.1), 0.22, 1.0 - detailFade);
			cover.y = saturate(crust * exposed * lerp(0.35, 1.0, highland) * lichen) * (1.0 - cover.x);
			const float3 grey = float3(0.62, 0.66, 0.55);
			const float3 orange = float3(0.74, 0.5, 0.2);
			lichenAlbedo = Color::Albedo(ColorManagement::DiffuseToWorking(lerp(grey, orange, smoothstep(0.55, 0.8, patch) * (0.4 + 0.6 * highland))));
		}
		return cover;
	}

	/**
	 * @brief Crack lines in frozen puddles: two ridged-noise layers, a few long cracks and a mesh of fine ones.
	 * @return Crack intensity, 0 to 1.
	 */
	float PuddleIceCracks(float3 positionWS)
	{
		const float2 p = positionWS.xy;
		const float coarse = abs(Random::perlinNoise(float3(p * 0.03, 5.1)));
		const float fine = abs(Random::perlinNoise(float3(p * 0.11, 9.7)));
		const float aa = max(length(fwidth(p)) * 0.03, 1e-4);
		return saturate(max(1.0 - smoothstep(0.0, 0.025 + aa, coarse), 0.6 * (1.0 - smoothstep(0.0, 0.03 + aa * 3.7, fine))));
	}

	/**
	 * @brief Spindrift: fine snow snaking downwind over lying snow in strong wind.
	 * @return Spindrift intensity on this pixel, 0 to 1 (brightens and mattes the snow under it).
	 */
	float Spindrift(float3 positionWS, float3 normal, float viewDistance)
	{
		const float drift = SharedData::wetnessEffectsSettings.SnowDrift;
		const float2 wind = SharedData::WindFieldAmbient.xy;
		const float speed = length(wind);
		const float strength = drift * smoothstep(0.35, 0.8, speed) * smoothstep(0.6, 0.85, normal.z) * (1.0 - smoothstep(2000.0, 4000.0, viewDistance));
		[branch] if (strength <= 0.01)
			return 0.0;
		const float2 along = wind / speed;
		const float2 coords = float2(dot(positionWS.xy, along), dot(positionWS.xy, float2(-along.y, along.x)));
		const float time = SharedData::Timer;
		const float travel = time * 450.0 * saturate(speed);
		// Long ribbons downwind, narrow across, slowly reshaping as they run
		const float ribbons = Random::perlinNoise(float3((coords.x - travel) * 0.004, coords.y * 0.02, time * 0.15)) * 0.5 + 0.5;
		const float grain = Random::perlinNoise(float3((coords.x - travel * 1.3) * 0.03, coords.y * 0.08, time * 0.6)) * 0.5 + 0.5;
		return saturate(smoothstep(0.55, 0.75, ribbons) * lerp(0.6, 1.0, grain) * strength);
	}

#endif
}

#endif
