#ifndef __SKIN_HLSLI__
#define __SKIN_HLSLI__

#include "Common/BRDF.hlsli"
#include "Common/Color.hlsli"
#include "Common/ColorManagement.hlsli"
#include "Common/LightDisk.hlsli"
#include "Common/LightingCommon.hlsli"
#include "Common/Math.hlsli"
#include "Common/Random.hlsli"
#include "Common/Shading.hlsli"
#include "Common/SharedData.hlsli"

namespace Skin
{
	float CalculateCurvature(float3 N)
	{
		const float3 dNdx = ddx(N);
		const float3 dNdy = ddy(N);
		return length(float2(dot(dNdx, dNdx), dot(dNdy, dNdy)));
	}

#if defined(PSHADER)
	cbuffer SkinPerGeometry : register(b7)
	{
		float4 skinPerGeometry;
		float4 skinMaterialFlags;
		SharedData::SkinData skinPerGeometryProfile;
		float4 skinFlowParams;
		float4 skinFlowLook;
		float4 skinMud;         // x coverage, y mud line above the feet, z wetness of the mud, w feet height (absolute world z)
		float4 skinGrime;       // x travel grime 0-1, y feet height (absolute world z)
		float4 skinGearParams;  // x darkening, y gloss, z patch noise scale, w enabled (Advanced Skin gear wetness)
	};

	SharedData::SkinData GetSkinData()
	{
		return skinPerGeometryProfile;
	}
#else
	SharedData::SkinData GetSkinData()
	{
		return SharedData::skinData;
	}
#endif
#if defined(CS_SKIN_SHADING)
	Texture2D<float4> TexSkinDetailNormal : register(t72);

	// Share of the pre-integrated wrap the deferred path applies, set per pixel by SetDeferredWrapWeight.
	static float deferredWrapWeight = 1.0;

	/**
	 * Screen-space SSS softens the light terminator only where its kernel spans a few pixels. A human
	 * profile reaches about 1.2 cm (0.84 game units); below ~3 pixels (distant characters) or with SSS
	 * off, the G-buffer pass blends in the forward path's pre-integrated wrap instead.
	 */
	void SetDeferredWrapWeight(float3 worldPosition)
	{
#	if defined(SSS)
		const float unitsPerPixel = max(length(ddx(worldPosition)), length(ddy(worldPosition)));
		const float kernelPixels = 0.84 / max(unitsPerPixel, 1e-4);
		deferredWrapWeight = saturate(1.5 - 0.5 * kernelPixels);
#	else
		deferredWrapWeight = 1.0;
#	endif
	}
	SamplerState DetailSampler : register(s15);

	Texture2D<float4> TexSkinFlow : register(t117);
	Texture2D<float4> TexSkinFlowWater : register(t118);

#	if defined(PSHADER)
	float4 SampleSkinFlow(float2 uv)
	{
		uint2 size;
		TexSkinFlow.GetDimensions(size.x, size.y);
		const float2 p = uv * size - 0.5;
		const int2 i = int2(floor(p));
		const float2 f = p - i;
		const int2 hi = int2(size) - 1;
		float4 sum = 0;
		float covered = 0;
		[unroll] for (int k = 0; k < 4; ++k)
		{
			const int2 o = int2(k & 1, k >> 1);
			const float4 t = TexSkinFlow.Load(int3(clamp(i + o, 0, hi), 0));
			const float w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) * (t.w > 0 ? 1.0 : 0.0);
			sum += t * w;
			covered += w;
		}
		return covered > 0 ? sum / covered : 0;
	}

	float SkinFlowValueNoise(float2 p)
	{
		const float2 i = floor(p);
		const float2 f = p - i;
		const float2 u = f * f * (3 - 2 * f);
		const float4 h = frac(sin(float4(dot(i, float2(127.1, 311.7)), dot(i + float2(1, 0), float2(127.1, 311.7)),
								   dot(i + float2(0, 1), float2(127.1, 311.7)), dot(i + 1, float2(127.1, 311.7)))) * 43758.5453);
		return lerp(lerp(h.x, h.y, u.x), lerp(h.z, h.w, u.x), u.y);
	}


	struct SkinFlowWetness
	{
		bool active;
		float gloss;
		float cover;
		float3 normal;
	};

	static const float kSkinFlowBeadMin = 0.04;
	static const float kSkinFlowDropRadius = 0.1;
	static const int2 kSkinFlowDirections[8] = { int2(1, 0), int2(1, 1), int2(0, 1), int2(-1, 1), int2(-1, 0), int2(-1, -1), int2(0, -1), int2(1, -1) };

	struct SkinFlowDrop
	{
		float height;
		float2 slope;
		float cover;
	};

	float4 SkinFlowRandom(int2 cell, uint seed)
	{
		uint4 v = uint4(asuint(cell), seed, 0x9E3779B9u) * 1664525u + 1013904223u;
		v.x += v.y * v.w;
		v.y += v.z * v.x;
		v.z += v.x * v.y;
		v.w += v.y * v.z;
		v ^= v >> 16u;
		v.x += v.y * v.w;
		v.y += v.z * v.x;
		v.z += v.x * v.y;
		v.w += v.y * v.z;
		return float4(v) * (1.0 / 4294967296.0);
	}

	float2 SkinFlowSpot(int2 id)
	{
		return float2(id) + lerp(0.35, 0.65, SkinFlowRandom(id, 1u).xy);
	}

	void SkinFlowCap(float2 d, float r, float2 f, float stretch, float footprint, inout SkinFlowDrop best)
	{
		const float along = dot(d, f);
		const float2 across = d - along * f;
		const float e = along > 0 ? stretch : 1.0 + 0.25 * (stretch - 1.0);
		const float alongS = along / e;
		const float rho = sqrt(alongS * alongS + dot(across, across));
		const float visible = saturate(3.0 * r / footprint - 0.5);
		const float cover = saturate((r - rho) / footprint + 0.5) * visible;
		if (cover <= 0)
			return;
		const float hc = 0.4 * r;
		const float R = (r * r + hc * hc) / (2 * hc);
		const float root = sqrt(R * R - min(rho * rho, r * r));
		const float height = root - (R - hc);
		if (height < best.height)
			return;
		best.height = height;
		best.slope = -(alongS / e * f + across) / root * visible;
		best.cover = cover;
	}

	SkinFlowWetness GetSkinFlowWetness(float2 uv, float3 worldPosition, float3 N, float exertion, float time)
	{
		SkinFlowWetness o;
		o.active = false;
		o.gloss = 0;
		o.cover = 0;
		o.normal = N;

		const float3 dpx = ddx(worldPosition);
		const float3 dpy = ddy(worldPosition);
		const float2 duvx = ddx(uv);
		const float2 duvy = ddy(uv);

		if (skinFlowParams.x <= 0.0 || skinFlowParams.y != 0.0 || skinFlowParams.w <= 0.0)
			return o;
		o.active = true;

		const float dropSize = skinFlowLook.x;
		const float4 g = SampleSkinFlow(saturate(uv));
		const float slope = saturate(length(g.xy));

		uint2 size;
		TexSkinFlowWater.GetDimensions(size.x, size.y);
		const int2 hi = int2(size) - 1;

		const float det = duvx.x * duvy.y - duvy.x * duvx.y;
		if (abs(det) < 1e-14)
			return o;
		const float3 dPdu = (dpx * duvy.y - dpy * duvx.y) / det;
		const float3 dPdv = (dpy * duvx.x - dpx * duvy.x) / det;
		const float3 tangent = dPdu - N * dot(dPdu, N);
		const float3 T = tangent * rsqrt(max(dot(tangent, tangent), 1e-20));
		const float3 B = cross(N, T);
		const float2x2 toWorld = float2x2(dot(dPdu, T), dot(dPdv, T), dot(dPdu, B), dot(dPdv, B)) / float(size.x);
		const float2 downhill = mul(toWorld, slope > 1e-3 ? g.xy : float2(0, 1));
		const float2 f = downhill * rsqrt(max(dot(downhill, downhill), 1e-20));

		const float2 c = saturate(uv) * float2(size);
		const int2 base = int2(floor(c));
		const float footprint = max(max(length(dpx), length(dpy)), 1e-4);

		SkinFlowDrop best;
		best.height = 0;
		best.slope = 0;
		best.cover = 0;
		float film = 0;
		float trail = 0;
		float weights = 0;
		// Loops, not unrolled: 25 inlined copies of the bead test were a fifth of the Lighting pixel shader at
		// D3DCOMPILE_SKIP_OPTIMIZATION and of its compile time. The body only Loads, so no gradient forces an unroll.
		[loop] for (int y = -2; y <= 2; ++y)
		{
			[loop] for (int x = -2; x <= 2; ++x)
			{
				const int2 id = base + int2(x, y);
				if (any(id < 0) || any(id > hi))
					continue;
				const float4 s = TexSkinFlowWater.Load(int3(id, 0));
				const float2 d = abs(float2(id) + 0.5 - c);
				const float w = saturate(1.5 - d.x) * saturate(1.5 - d.y);
				film += (s.x > kSkinFlowBeadMin ? 0.0 : s.x / kSkinFlowBeadMin) * w;
				trail += s.y * w;
				weights += w;
				if (s.x > kSkinFlowBeadMin) {
					const float r = kSkinFlowDropRadius * dropSize * pow(clamp(s.x, kSkinFlowBeadMin, 2.0), 1.0 / 3.0);
					if (s.w >= 1.0) {
						const int2 step = kSkinFlowDirections[int(s.w) - 1];
						const float2 centre = lerp(SkinFlowSpot(id), SkinFlowSpot(id + step), s.z);
						const float2 path = mul(toWorld, float2(step));
						SkinFlowCap(mul(toWorld, c - centre), r, path * rsqrt(max(dot(path, path), 1e-20)), 1.5, footprint, best);
					} else {
						SkinFlowCap(mul(toWorld, c - SkinFlowSpot(id)), r, f, 1.0 + 0.9 * slope * r / (0.16 * dropSize), footprint, best);
					}
				}
			}
		}
		film = saturate(film / max(weights, 1e-4));
		trail = smoothstep(0.2, 0.9, trail / max(weights, 1e-4));

		const float2 s = best.slope;
		o.normal = normalize(N - (s.x * T + s.y * B));
		o.cover = best.cover;
		o.gloss = max(skinFlowLook.y * max(max(film, trail), saturate(exertion)), best.cover);
		return o;
	}

	float3 SkinFlowWaterHeat(float2 uv)
	{
		uint2 size;
		TexSkinFlowWater.GetDimensions(size.x, size.y);
		const float2 s = TexSkinFlowWater.Load(int3(min(uint2(saturate(uv) * size), size - 1), 0)).xy;
		const float w = saturate(s.x);
		float3 heat = w < 0.5 ? lerp(float3(0.0, 0.03, 0.2), float3(0.0, 0.75, 0.9), w * 2.0) : lerp(float3(0.0, 0.75, 0.9), float3(1.0, 0.9, 0.1), w * 2.0 - 1.0);
		if (s.x >= 1.0)
			heat = float3(1, 1, 1);
		return heat + float3(0.0, 0.45, 0.05) * saturate(s.y) * (1.0 - w);
	}

	bool GetSkinFlowDebugColor(float2 uv, float time, out float3 color)
	{
		color = 0;
		if (skinFlowParams.x <= 0.0 || skinFlowParams.y < 1.0)
			return false;
		const float4 g = SampleSkinFlow(saturate(uv));
		if (g.w <= 0) {
			color = float3(1, 0, 1);
			return true;
		}
		if (skinFlowParams.y == 2.0) {
			color = SkinFlowWaterHeat(uv);
			return true;
		}
		const float slope = saturate(length(g.xy));
		const float kCellsPerUV = 96.0;
		const float kTravel = 3.0;
		const float phase0 = frac(time);
		const float phase1 = frac(time + 0.5);
		const float2 p = uv * kCellsPerUV;
		const float n0 = SkinFlowValueNoise(p - g.xy * kTravel * phase0);
		const float n1 = SkinFlowValueNoise(p - g.xy * kTravel * phase1 + 17.3);
		const float blend = abs(2.0 * phase0 - 1.0);
		const float speckle = smoothstep(0.45, 0.85, lerp(n0, n1, blend));
		const float3 tint = lerp(float3(0.10, 0.30, 1.00), float3(1.00, 0.25, 0.05), slope);
		color = tint * (0.3 + 0.7 * speckle);
		return true;
	}
#	endif


	float3x3 SurfaceBasis(float3 position, float3 normal, float2 uv)
	{
		float3 dx = ddx(position), dy = ddy(position);
		float2 du = ddx(uv), dv = ddy(uv);
		float determinant = du.x * dv.y - du.y * dv.x;
		float signUV = determinant < 0 ? -1.0f : 1.0f;
		float3 tangent = (dx * dv.y - dy * du.y) * signUV;
		tangent -= normal * dot(normal, tangent);
		float3 fallbackAxis = abs(normal.z) < 0.999f ? float3(0, 0, 1) : float3(0, 1, 0);
		if (abs(determinant) < 1e-12f || dot(tangent, tangent) < 1e-12f)
			tangent = cross(fallbackAxis, normal);
		tangent = normalize(tangent);
		float3 bitangent = (dy * du.x - dx * dv.x) * signUV;
		float handedness = dot(cross(normal, tangent), bitangent) < 0 ? -1.0f : 1.0f;
		return float3x3(tangent, cross(normal, tangent) * handedness, normal);
	}

	// [Jorge Jimenez, Diego Gutierrez 2015, "Separable Subsurface Scattering"]
	// https://www.iryoku.com/separable-sss/
	float3 SSSSTransmittance(float translucency, float sssWidth, float NdotL, float d, float2 disk)
	{
		/**
		* Calculate the scale of the effect.
		*/
		float scale = 8.25 * (1.0 - translucency) / sssWidth;

		/**
		* First we shrink the position inwards the surface to avoid artifacts:
		* (Note that this can be done once for all the lights)
		*/
		// float4 shrinkedPos = float4(worldPosition - 0.005 * worldNormal, 1.0);

		/**
		* Now we calculate the thickness from the light point of view:
		*/
		// float4 shadowPosition = mul(shrinkedPos, lightViewProjection);
		// float d1 = SSSSSampleShadowmap(shadowPosition.xy / shadowPosition.w).r; // 'd1' has a range of 0..1
		// float d2 = shadowPosition.z; // 'd2' has a range of 0..'lightFarPlane'
		// d1 *= lightFarPlane; // So we scale 'd1' accordingly:
		// float d = scale * abs(d1 - d2);
		d = scale * abs(d);  // Use the passed 'd' value instead of calculating it here.

		/**
		* Armed with the thickness, we can now calculate the color by means of the
		* precalculated transmittance profile.
		* (It can be precomputed into a texture, for maximum performance):
		*/
		float dd = -d * d;
		float3 profile = float3(0.233, 0.455, 0.649) * exp(dd / 0.0064) +
		                 float3(0.1, 0.336, 0.344) * exp(dd / 0.0484) +
		                 float3(0.118, 0.198, 0.0) * exp(dd / 0.187) +
		                 float3(0.113, 0.007, 0.007) * exp(dd / 0.567) +
		                 float3(0.358, 0.004, 0.0) * exp(dd / 1.99) +
		                 float3(0.078, 0.0, 0.0) * exp(dd / 7.41);

		/**
		* Using the profile, we finally approximate the transmitted lighting from
		* the back of the object:
		*/
		return profile * LightDisk::WrappedCosine(-NdotL, 0.3, 1.0, disk);
	}

	float3 DualSpecularGGX(float AverageRoughness, float Lobe0Roughness, float Lobe1Roughness, float LobeMix, float3 SpecularColor, float NdotL, float NdotV, float NdotH, float VdotH, float2 disk, out float3 F)
	{
		const float lobe0 = BRDF::D_GGX(max(Lobe0Roughness, 0.04), NdotH) * LightDisk::GGXNormalization(max(Lobe0Roughness, 0.04), disk);
		const float lobe1 = BRDF::D_GGX(max(Lobe1Roughness, 0.04), NdotH) * LightDisk::GGXNormalization(max(Lobe1Roughness, 0.04), disk);
		float D = lerp(lobe0, lobe1, LobeMix);
		float G = BRDF::Vis_SmithJointApprox(AverageRoughness, NdotV, NdotL);
		F = BRDF::F_Schlick(SpecularColor, VdotH);

		return D * G * F;
	}

	float3 CharlieSpecular(float3 N, float3 V, float3 L, float NdotV, MaterialProperties material)
	{
		const float3 H = normalize(V + L);
		const float NdotL = clamp(dot(N, L), 1e-5, 1.0);
		return BRDF::D_Charlie(material.FuzzRoughness, saturate(dot(N, H))) * BRDF::Vis_Neubelt(NdotV, NdotL) *
		       BRDF::F_Schlick(material.FuzzColor, saturate(dot(V, H))) * NdotL;
	}

	float FilterRoughness(float roughness, float3 normalDx, float3 normalDy)
	{
		const float variance = 0.25 * (dot(normalDx, normalDx) + dot(normalDy, normalDy));
		const float alpha = roughness * roughness;
		return sqrt(sqrt(saturate(alpha * alpha + min(2.0 * variance, 0.18))));
	}

	float NormalMapShadow(Texture2D<float4> normalTexture, SamplerState normalSampler, float2 uv, float3x3 decode, float3x3 frame, float3 lightDir, float worldPerUV, float footprint, float4 shadowParams)
	{
		const float maxSlope = 2.7;
		const float3 localLight = mul(frame, lightDir);
		const float lengthXY = length(localLight.xy);
		if (lengthXY < 1e-3)
			return 1.0;
		const float tanElevation = max(localLight.z, 0.0) / lengthXY;
		if (tanElevation >= maxSlope)
			return 1.0;

		const float2 dir = localLight.xy / lengthXY;
		const float uvPerWorld = rcp(max(worldPerUV, 1e-4));
		const float traceLength = shadowParams.y;
		const float hardness = shadowParams.z;
		float2 dimensions;
		normalTexture.GetDimensions(dimensions.x, dimensions.y);
		const float texDim = max(dimensions.x, dimensions.y);

		const uint stepCount = 8;
		float height = 0.0;
		float occlusion = 0.0;
		float previousEnd = 0.0;
		[loop] for (uint i = 1; i <= stepCount; i++)
		{
			const float t = (float)i / (float)stepCount;
			const float end = traceLength * t * t;
			const float stepLength = end - previousEnd;
			const float2 sampleUV = uv + dir * ((previousEnd + stepLength * 0.5) * uvPerWorld);
			const float mipLevel = log2(max(max(footprint, stepLength * uvPerWorld) * texDim, 1.0));
			const float3 encoded = normalTexture.SampleLevel(normalSampler, sampleUV, mipLevel).xyz;
#	if defined(MODELSPACENORMALS)
			const float3 n = mul(frame, normalize(mul(decode, encoded.xzy * 2.0 - 1.0)));
#	else
			const float3 n = mul(frame, normalize(mul(decode, encoded * 2.0 - 1.0)));
#	endif
			const float slope = -dot(n.xy, dir) / max(n.z, 0.35);
			height += stepLength * (slope - tanElevation);
			occlusion = max(occlusion, height / end * (1.0 - t * t));
			if (occlusion * hardness >= 1.0 || height + (maxSlope - tanElevation) * (traceLength - end) <= 0.0)
				break;
			previousEnd = end;
		}
		return 1.0 - saturate(occlusion * hardness) * shadowParams.x;
	}

	float3 PenumbraScattering(float shadow)
	{
		const float3 bleed = float3(0.6, 0.15, 0.1);
		const float s = saturate(shadow);
		return s + bleed * s * (1.0 - s);
	}

	void SkinDirectLightInput(
		out DirectLightingOutput lightingOutput,
		DirectContext context,
		MaterialProperties material)
	{
		lightingOutput = (DirectLightingOutput)0;
		context.lightColor *= Color::PBRLightingCompensation * PenumbraScattering(context.detailedShadow);

		const float3 N = context.worldNormal;
		const float3 V = context.viewDir;
		const float3 L = context.lightDir;
		const float3 specularLight = LightDisk::SpecularDirection(N, V, L, context.lightDisk);
		const float3 H = context.lightDisk.x > 0.0 ? normalize(V + specularLight) : context.halfVector;

		const float oNdotL = dot(N, L);
		const float diffuseCosine = max(LightDisk::DiffuseCosine(oNdotL, context.lightDisk), 1e-5);
		const float NdotL = clamp(dot(N, specularLight), 1e-5, 1.0);
		float NdotV = saturate(abs(dot(N, V)) + EPSILON_DOT_CLAMP);
		float NdotH = saturate(dot(N, H));
		float VdotH = saturate(dot(V, H));

		float averageRoughness = lerp(material.Roughness, material.RoughnessSecondary, material.SecondarySpecIntensity);
		SharedData::SkinData skinData = GetSkinData();

#	if defined(DEFERRED)
		const float3 wrap = float3(0.4, 0.15, 0.1) * saturate(skinData.sssParams.z) * deferredWrapWeight;
#	else
		const float3 wrap = float3(0.4, 0.15, 0.1) * saturate(skinData.sssParams.z);
#	endif
		const float3 scatteredCosine = all(wrap <= 0.0) ? diffuseCosine : max(float3(
											   LightDisk::WrappedCosine(oNdotL, wrap.x, rcp(1.0 + wrap.x), context.lightDisk),
											   LightDisk::WrappedCosine(oNdotL, wrap.y, rcp(1.0 + wrap.y), context.lightDisk),
											   LightDisk::WrappedCosine(oNdotL, wrap.z, rcp(1.0 + wrap.z), context.lightDisk)),
			1e-5);

		lightingOutput.diffuse += context.lightColor * scatteredCosine * BRDF::Diffuse_Burley(averageRoughness, NdotV, diffuseCosine, saturate(dot(V, context.halfVector)));
		float3 F;
		float3 F0 = material.F0;

		lightingOutput.specular += DualSpecularGGX(averageRoughness, material.Roughness, material.RoughnessSecondary, material.SecondarySpecIntensity, F0, NdotL, NdotV, NdotH, VdotH, context.lightDisk, F) * context.lightColor * NdotL;

		lightingOutput.specular *= material.DirectSpecularEnergyCompensation;
		lightingOutput.diffuse *= 1 - F;

		if (material.FuzzWeight > 0.0) {
			float3 fuzzF = BRDF::F_Schlick(material.FuzzColor, saturate(dot(V, context.halfVector)));
			float3 fuzzSpecular = CharlieSpecular(N, V, L, NdotV, material);
			if (context.lightDisk.x > 0.0) {
				float3 center, x, y;
				LightDisk::QuadratureAxes(L, context.lightDisk, center, x, y);
				fuzzSpecular = 0.25 * (CharlieSpecular(N, V, center + x, NdotV, material) + CharlieSpecular(N, V, center - x, NdotV, material) +
										  CharlieSpecular(N, V, center + y, NdotV, material) + CharlieSpecular(N, V, center - y, NdotV, material));
			}
			fuzzSpecular *= context.lightColor;
			float2 fuzzSpecularBRDF = BRDF::EnvBRDFApproxLazarov(material.FuzzRoughness, NdotV);
			fuzzSpecular *= 1 + material.FuzzColor * (1 / (fuzzSpecularBRDF.x + fuzzSpecularBRDF.y) - 1);

			float3 retainedEnergy = 1.0f - saturate(fuzzF * material.FuzzWeight);
			lightingOutput.diffuse *= retainedEnergy;
			lightingOutput.specular *= retainedEnergy;
			lightingOutput.specular += fuzzSpecular * material.FuzzWeight;
		}

		float3 sssTransmittance = SSSSTransmittance(
									  0.0f,
									  max(skinData.sssParams.y, 1e-4f),
									  oNdotL,
									  material.Thickness,
									  context.lightDisk) *
		                          skinData.sssParams.x * skinData.sssParams.w;
		lightingOutput.transmission = min(sssTransmittance * context.lightColor * context.softShadow * material.BaseColor, context.lightColor);
	}

	void SkinIndirectLobeWeights(
		out IndirectLobeWeights lobeWeights,
		MaterialProperties material,
		IndirectContext context)
	{
		lobeWeights = (IndirectLobeWeights)0;

		const float3 N = context.worldNormal;
		const float3 V = context.viewDir;
		const float3 VN = context.vertexNormal;

		float NdotV = saturate(dot(N, V));

		float averageRoughness = lerp(material.Roughness, material.RoughnessSecondary, material.SecondarySpecIntensity);

		float2 specularBRDF = BRDF::EnvBRDF(averageRoughness, NdotV);

		lobeWeights.specular = material.F0 * specularBRDF.x + specularBRDF.y;

		lobeWeights.diffuse = material.BaseColor * (1.0 - saturate(lobeWeights.specular));
		lobeWeights.specular *= 1 + material.F0 * (1 / (specularBRDF.x + specularBRDF.y) - 1);

		float3 R = reflect(-V, N);
		float horizon = min(1.0 + dot(R, VN), 1.0);
		horizon *= horizon;
		lobeWeights.specular *= horizon;

		float3 diffuseAO = MultiBounceAO(material.BaseColor, material.AO);
		float3 specularAO = MultiBounceAO(material.F0, SpecularAOLagarde(NdotV, material.AO, averageRoughness));

		lobeWeights.diffuse *= diffuseAO;
		lobeWeights.specular *= specularAO;
	}

	float FBM(float2 uv, float base_scale, int octaves, float lacunarity, float persistence, float z_offset_multiplier)
	{
		float total = 0.0;
		float frequency = base_scale;
		float amplitude = 1.0;
		float max_amplitude = 0.0;
		for (int i = 0; i < octaves; i++) {
			total += amplitude * (Random::perlinNoise(float3(uv * frequency, (float)i * z_offset_multiplier)) + 1.0) * 0.5;

			max_amplitude += amplitude;
			amplitude *= persistence;
			frequency *= lacunarity;
		}
		if (max_amplitude > 0.0) {
			return total / max_amplitude;
		}
		return 0.0;
	}

	float PerlinNoise(float2 uv, float scale, float lacunarity, float persistence, float strength)
	{
		if (strength <= 0.001f) {
			return 0.0f;
		}
		if (strength >= 0.999f) {
			return 1.0f;
		}
		int octaves = 5;
		float z_offset_multiplier = 7.375f;

		float noise_value = FBM(uv, scale, octaves, lacunarity, persistence, z_offset_multiplier);

		float dynamic_threshold = 1.0f - strength;

		float sweat_intensity = saturate((noise_value - dynamic_threshold) / strength);

		sweat_intensity = pow(sweat_intensity, 1.5f);

		if (strength > 0.8f) {
			sweat_intensity = sweat_intensity * saturate(0.99f - (strength - 0.8f) * 5.0f) + (strength - 0.8f) * 5.0f;
		}
		return pow(sweat_intensity, 0.1f);
	}
#endif

#if defined(PSHADER)
	/**
	 * @brief Mud caked on an actor's boots and legs, 0 to 1 (Astral fork, simulated by SnowDeformation).
	 * @param z Absolute world height of the pixel.
	 * @param modelPosition Model-space position, so the splatter rides with the mesh.
	 */
	float GetMud(float z, float3 modelPosition)
	{
		[branch] if (skinMud.x <= 0.0)
			return 0.0;
		const float height = z - skinMud.w;
		const float splatter = Random::perlinNoise(modelPosition * 0.35) * 0.5 + 0.5;
		const float mudLine = skinMud.y * lerp(0.7, 1.15, splatter);
		const float below = 1.0 - smoothstep(mudLine - 3.0, mudLine + 1.0, height);
		// Solid near the feet, breaking into blotches toward the line
		const float depth = 1.0 - saturate(height / max(skinMud.y, 1.0));
		const float blotches = smoothstep(0.3, 0.6, splatter + depth * 0.6);
		// Above the line, flung drops build up on whatever is worn there (trousers, robe hems, greaves): sparse
		// specks up to 2.5 lines high, thinning with height and filling in as the mud amount grows.
		const float splashTop = skinMud.y * 2.5;
		const float splashHeight = saturate((height - mudLine) / max(splashTop - mudLine, 1.0));
		const float specks = Random::perlinNoise(modelPosition * 0.6 + 31.7) * 0.5 + 0.5;
		const float splash = smoothstep(0.78 - 0.18 * skinMud.x, 0.86 - 0.18 * skinMud.x, specks + 0.25 * (1.0 - splashHeight)) * (1.0 - splashHeight) * step(mudLine, height);
		return saturate(skinMud.x * max(below * blotches, splash * 0.85));
	}

	/**
	 * @brief Travel grime on the player and followers, 0 to 1: road dust and dirt worked into skin and clothes.
	 * Patchy at every height, heaviest from the knees down, where the road throws it up.
	 * @param z Absolute world height of the pixel.
	 * @param modelPosition Model-space position, so the patches ride with the mesh.
	 */
	float GetGrime(float z, float3 modelPosition)
	{
		[branch] if (skinGrime.x <= 0.0)
			return 0.0;
		const float height = saturate((z - skinGrime.y) / 150.0);
		const float patches = Random::perlinNoise(modelPosition * 0.12 + 7.3) * 0.5 + 0.5;
		const float fine = Random::perlinNoise(modelPosition * 0.9 + 3.1) * 0.5 + 0.5;
		const float shape = saturate(patches * 0.75 + fine * 0.25 + (1.0 - height) * 0.35);
		const float threshold = 1.0 - skinGrime.x;
		return smoothstep(threshold * 0.9, threshold * 0.9 + 0.35, shape) * lerp(1.0, 0.55, height) * skinGrime.x;
	}

	/** @brief Mud albedo in the working space: dark when fresh, lighter and dusty as it dries. */
	float3 MudAlbedo()
	{
		return Color::Albedo(ColorManagement::DiffuseToWorking(lerp(float3(0.30, 0.24, 0.18), float3(0.13, 0.10, 0.07), skinMud.z)));
	}
#endif

	float2 GetWetness(float z, float3 modelNormal)
	{
		if (!any(skinPerGeometry.xyw))
			return 0.f;

		float waterWet = 0.0f;
		float waterLevel = skinPerGeometry.z;

		waterWet = skinPerGeometry.y * (1 - smoothstep(waterLevel - 2.5f, waterLevel + 2.5f, z));
		waterWet = max(waterWet, skinPerGeometry.w);

		float sweatWet = skinPerGeometry.x;
#if !defined(SKIN)
		sweatWet *= 1.0f - saturate(dot(modelNormal, float3(0, 0, 1)));
#endif
		return float2(sweatWet, waterWet);
	}
}

#endif  // __SKIN_HLSLI__
