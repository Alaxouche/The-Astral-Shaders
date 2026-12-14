// Procedural particle shapes (no textures): ovate and lobed leaves with a stem and midrib, petals, pollen motes and
// seed fluff. Lighting was done per particle in SeasonsParticlesCS; here only the shape, a soft fade against the
// scene depth, and motion vectors for the opaque part of leaves and petals.

#include "Common/FrameBuffer.hlsli"
#include "Common/PreExposure.hlsli"
#include "Common/SharedData.hlsli"
#include "Seasons/SeasonsParticles.hlsli"

#if defined(TERRAIN_BLENDING)
Texture2D<float> SceneDepth : register(t0);
#else
Texture2D<SCENE_DEPTH_FORMAT> SceneDepth : register(t0);
#endif

struct PS_INPUT
{
	float4 Position : SV_POSITION;
	float2 TexCoord : TEXCOORD0;
	nointerpolation float4 Color : COLOR0;
	nointerpolation uint2 PackedSeed : TEXCOORD1;
	nointerpolation float Softness : TEXCOORD2;
	float ViewDepth : TEXCOORD3;
	float4 CurrentClip : TEXCOORD4;
	float4 PreviousClip : TEXCOORD5;
};

struct PS_OUTPUT
{
	float4 Color : SV_Target0;
	float4 MotionVector : SV_Target1;
};

namespace SeasonsParticles
{
	// Coverage from a signed distance (negative inside), antialiased over about a pixel.
	float Coverage(float distance)
	{
		return saturate(0.5 - distance / max(fwidth(distance), 1e-4));
	}

	// Leaf with its stem at -y and its tip at +y. tint: midrib and edge darkening.
	float LeafShape(float2 uv, uint seed, out float tint)
	{
		// A slight curl across the blade.
		uv.x += (Hash(seed, 22) - 0.5) * 0.3 * (uv.y * uv.y - 1.0);
		float distance;
		if (Hash(seed, 21) < 0.55) {
			// Ovate (aspen, birch, beech): widest below the middle, pointed tip.
			float t = saturate((uv.y + 0.78) / 1.72);
			float halfWidth = 0.62 * pow(saturate(sin(3.14159265 * pow(t, 0.75))), 0.85);
			distance = max(abs(uv.x) - halfWidth, max(-0.78 - uv.y, uv.y - 0.94));
		} else {
			// Lobed (maple, oak): five lobes, the two at the base smaller.
			float2 q = uv - float2(0.0, 0.08);
			float angle = atan2(q.x, q.y);
			float lobes = pow(abs(cos(angle * 2.5)), 2.0);
			float radius = (0.5 + 0.36 * lobes) * lerp(1.0, 0.7, saturate(-cos(angle)));
			distance = length(q) - radius;
		}
		float blade = Coverage(distance);
		float stemDistance = max(abs(uv.x) - 0.03, abs(uv.y + 0.86) - 0.14);
		float stem = Coverage(stemDistance);

		float midrib = exp(-uv.x * uv.x * 500.0) * step(-0.8, uv.y);
		float edge = saturate(1.0 + distance * 7.0);
		tint = (1.0 - 0.22 * midrib) * (1.0 - 0.25 * edge * edge);
		tint = lerp(tint, 0.6, stem * (1.0 - blade));
		return max(blade, stem);
	}

	// A pair of pine needles joined at the sheath (-y), splayed a little; the quad is already narrow across x.
	float NeedleShape(float2 uv, uint seed, out float tint)
	{
		float splay = lerp(0.15, 0.45, Hash(seed, 23));
		float t = saturate((uv.y + 0.95) / 1.9);
		float taper = lerp(0.3, 0.08, t * t);
		float a = abs(uv.x - splay * t) - taper;
		float b = abs(uv.x + splay * t) - taper;
		float distance = max(min(a, b), max(-0.95 - uv.y, uv.y - 0.95));
		float sheath = Coverage(max(abs(uv.x) - 0.22, abs(uv.y + 0.88) - 0.08));
		tint = lerp(1.0 - 0.2 * t, 0.55, sheath);
		return max(Coverage(distance), sheath);
	}

	float PetalShape(float2 uv, out float tint)
	{
		float2 q = uv * float2(1.0, 0.85) - float2(0.0, 0.1);
		float distance = length(q) - 0.85 + 0.25 * exp(-q.x * q.x * 40.0) * saturate(q.y * 2.0);  // Notched tip
		tint = 1.0 + 0.12 * saturate(1.0 - length(uv));
		return Coverage(distance);
	}

	float SeedShape(float2 uv, uint seed, out float tint)
	{
		float radius = length(uv);
		float angle = atan2(uv.y, uv.x);
		float filaments = pow(saturate(cos(angle * 7.0 + Hash(seed, 26) * 6.2831853)), 18.0) * saturate(1.0 - radius) * smoothstep(0.08, 0.25, radius);
		float halo = exp(-radius * radius * 4.0) * 0.3;
		float core = exp(-radius * radius * 70.0);
		tint = lerp(1.0, 0.45, core);
		return saturate(core + filaments * 0.8 + halo) * step(radius, 1.0);
	}
}

PS_OUTPUT main(PS_INPUT input)
{
	uint type = SeasonsParticles::GetType(input.PackedSeed.x);
	uint seed = input.PackedSeed.y;
	float2 uv = input.TexCoord;

	float tint = 1.0;
	float glow = 0.0;
	float shape;
	if (type == SeasonsParticles::TypeLeaf) {
		shape = SeasonsParticles::LeafShape(uv, seed, tint);
	} else if (type == SeasonsParticles::TypeNeedle) {
		shape = SeasonsParticles::NeedleShape(uv, seed, tint);
	} else if (type == SeasonsParticles::TypePetal) {
		shape = SeasonsParticles::PetalShape(uv, tint);
	} else if (type == SeasonsParticles::TypePollen) {
		float radiusSquared = dot(uv, uv);
		shape = exp(-radiusSquared * 5.0) * step(radiusSquared, 1.0);
		glow = exp(-radiusSquared * 14.0) * 0.5;
	} else {
		shape = SeasonsParticles::SeedShape(uv, seed, tint);
	}

	float sceneDepth = SharedData::GetScreenDepth(SceneDepth.Load(int3(input.Position.xy, 0)));
	float softness = saturate((sceneDepth - input.ViewDepth) / input.Softness);
	float coverage = shape * softness;
	float alpha = saturate(coverage * input.Color.a);
	if (alpha <= 0.002)
		discard;

	PS_OUTPUT output;
	float3 color = input.Color.rgb * tint * alpha + input.Color.rgb * glow * softness * input.Color.a;
	output.Color = float4(PreExposure::Encode(max(color, 0.0)), alpha);

	// Leaves and petals are opaque where solid: there they own the pixel's motion. Motes stay see-through.
	float2 current = input.CurrentClip.xy / input.CurrentClip.w;
	float2 previous = input.PreviousClip.xy / input.PreviousClip.w;
	bool solid = SeasonsParticles::IsFlat(type) && coverage > 0.5 && input.Color.a > 0.5;
	output.MotionVector = float4(float2(-0.5, 0.5) * (current - previous), 0.0, solid ? 1.0 : 0.0);
	return output;
}
