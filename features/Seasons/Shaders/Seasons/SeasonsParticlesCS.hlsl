// Spawns, moves and lights the seasonal particles, one thread per slot.
// Slots below ActiveCount respawn when they die; slots above it live out their life, so a drop in density fades
// instead of popping.

#include "Common/FrameBuffer.hlsli"
#include "Common/SharedData.hlsli"
#include "Common/ShadowSampling.hlsli"
#include "Seasons/Seasons.hlsli"
#include "Seasons/SeasonsParticles.hlsli"

#if defined(TERRAIN_BLENDING)
Texture2D<float> SceneDepth : register(t0);
#else
Texture2D<SCENE_DEPTH_FORMAT> SceneDepth : register(t0);
#endif
Texture2DArray<float> DirectionalShadowMap : register(t1);

SamplerComparisonState ShadowSampler : register(s0);

RWStructuredBuffer<SeasonsParticles::Particle> Particles : register(u0);
RWStructuredBuffer<uint> LiveCount : register(u1);

groupshared uint groupLiveCount;

namespace SeasonsParticles
{
	static const float TAU = 6.2831853;

	struct Motion
	{
		float fallSpeed;    // Terminal fall speed, units/s
		float windCoupling;  // Share of the wind the particle rides
		float swing;         // Side-to-side flutter speed, units/s
		float drag;          // How fast velocity follows its target, 1/s
		float turbulence;    // Small-scale eddies, units/s at no wind
		float reach;         // Share of the max distance the type lives in
		float opacity;
	};

	Motion GetMotion(uint type, uint seed)
	{
		Motion motion;
		if (type == TypeLeaf) {
			motion.fallSpeed = lerp(55.0, 95.0, Hash(seed, 30));
			motion.windCoupling = 0.85;
			motion.swing = lerp(35.0, 80.0, Hash(seed, 31));
			motion.drag = 2.5;
			motion.turbulence = 25.0;
			motion.reach = 1.0;
			motion.opacity = 1.0;
		} else if (type == TypeNeedle) {
			// Thin and heavy for their area: they drop fast and spin rather than flutter.
			motion.fallSpeed = lerp(95.0, 150.0, Hash(seed, 30));
			motion.windCoupling = 0.7;
			motion.swing = lerp(8.0, 20.0, Hash(seed, 31));
			motion.drag = 3.0;
			motion.turbulence = 15.0;
			motion.reach = 0.9;
			motion.opacity = 1.0;
		} else if (type == TypePetal) {
			motion.fallSpeed = lerp(30.0, 50.0, Hash(seed, 30));
			motion.windCoupling = 0.9;
			motion.swing = lerp(25.0, 55.0, Hash(seed, 31));
			motion.drag = 2.0;
			motion.turbulence = 30.0;
			motion.reach = 0.8;
			motion.opacity = 0.95;
		} else if (type == TypePollen) {
			motion.fallSpeed = 3.0;
			motion.windCoupling = 0.6;
			motion.swing = 0.0;
			motion.drag = 1.2;
			motion.turbulence = 14.0;
			motion.reach = 0.5;
			motion.opacity = 0.75;
		} else {
			motion.fallSpeed = lerp(12.0, 24.0, Hash(seed, 30));
			motion.windCoupling = 0.95;
			motion.swing = 0.0;
			motion.drag = 1.0;
			motion.turbulence = 22.0;
			motion.reach = 0.65;
			motion.opacity = 0.85;
		}
		return motion;
	}

	// Bilinear over the 3 x 3 wind samples around the camera: xy velocity (units/s), z gust.
	float3 SampleWind(float2 positionXY)
	{
		float2 grid = clamp((positionXY - WindGrid.xy) * WindGrid.z, 0.0, 2.0);
		uint2 cell = min(uint2(grid), 1u);
		float2 f = grid - float2(cell);
		uint k = cell.y * 3 + cell.x;
		float3 bottom = lerp(Wind[k].xyz, Wind[k + 1].xyz, f.x);
		float3 top = lerp(Wind[k + 3].xyz, Wind[k + 4].xyz, f.x);
		return lerp(bottom, top, f.y);
	}

	// Eddies a few metres across, drifting with time: keeps neighbours from moving in lockstep.
	float3 Turbulence(float3 position, float time, float phase)
	{
		return float3(
			sin(position.y * 0.0041 + time * 1.3 + phase) + 0.5 * sin(position.z * 0.011 - time * 2.1 + phase * 2.3),
			cos(position.x * 0.0037 - time * 1.1 + phase * 1.7) + 0.5 * cos(position.z * 0.009 + time * 1.7 + phase),
			0.6 * sin(position.x * 0.0029 + position.y * 0.0033 + time * 0.9 + phase * 3.1));
	}

	float GetTreeCdf(uint cell)
	{
		return TreeCdf[cell >> 2][cell & 3];
	}

	// The tree cell a uniform random number falls in, by binary search over the cumulative weights.
	uint FindTreeCell(float u)
	{
		uint lo = 0;
		uint hi = 255;
		[unroll] for (uint step = 0; step < 8; ++step)
		{
			uint mid = (lo + hi) >> 1;
			if (GetTreeCdf(mid) < u)
				lo = mid + 1;
			else
				hi = mid;
		}
		return lo;
	}

	uint PackAlbedo(float3 color)
	{
		uint3 c = uint3(round(saturate(color) * 255.0));
		return c.r | (c.g << 8) | (c.b << 16);
	}

	float3 UnpackAlbedo(uint packed)
	{
		return float3(packed & 0xFFu, (packed >> 8) & 0xFFu, (packed >> 16) & 0xFFu) / 255.0;
	}

	// Gamma-space albedo: autumn leaves take the palette of the grove they fall from (Seasons::ApplyFoliage).
	float3 GetAlbedo(uint type, uint seed, float3 position)
	{
		float3 hsv;
		if (type == TypeLeaf) {
			float2 p = position.xy * SharedData::seasonsSettings.InvPatchSize;
			float palette = Seasons::ValueNoise(p * 2.37 + 19.1);
			hsv = float3(lerp(0.135, 0.015, palette * palette) + (Hash(seed, 40) - 0.5) * 0.05, lerp(0.65, 0.9, Hash(seed, 41)), lerp(0.38, 0.62, Hash(seed, 42)));
			float variant = Hash(seed, 43);
			if (variant < 0.15)
				hsv = float3(0.06 + 0.02 * Hash(seed, 44), 0.5, 0.3);  // Already dead and brown
			else if (variant < 0.15 + 0.15 * (1.0 - Params2.z))
				hsv = float3(0.19, 0.55, 0.45);  // Early fall, still yellow-green
		} else if (type == TypeNeedle) {
			// Dead needles: rust to russet brown, a few still dull yellow-green or already grey.
			hsv = float3(lerp(0.045, 0.085, Hash(seed, 40)), lerp(0.55, 0.8, Hash(seed, 41)), lerp(0.3, 0.5, Hash(seed, 42)));
			float variant = Hash(seed, 43);
			if (variant < 0.12)
				hsv = float3(0.07, 0.25, 0.32);
			else if (variant < 0.2)
				hsv = float3(0.13, 0.45, 0.42);
		} else if (type == TypePetal) {
			hsv = float3(0.95 + 0.04 * Hash(seed, 40), lerp(0.08, 0.3, Hash(seed, 41)), 0.95);
		} else if (type == TypePollen) {
			hsv = float3(0.14, 0.45, 1.0);
		} else {
			hsv = float3(0.12, 0.06, 0.92);
		}
		hsv.x = frac(hsv.x);
		return Color::HSVtoRGB(saturate(hsv));
	}

	void Spawn(inout Particle particle, uint seed, float3 camera)
	{
		float pick = Hash(seed, 1);
		uint type = pick < Shares.x ? TypeLeaf : (pick < Shares.y ? TypePollen : (pick < Shares.z ? TypePetal : TypeSeed));
		Motion motion = GetMotion(type, seed);
		float needleShare = Params3.x;

		float radius = Params.x * motion.reach * sqrt(Hash(seed, 2));
		float angle = Hash(seed, 3) * TAU;
		float height = Hash(seed, 4);
		float3 position = float3(camera.xy + float2(cos(angle), sin(angle)) * radius, camera.z);
		if (type == TypeLeaf) {
			position.z += lerp(-100.0, 900.0, height);
			// Most leaves fall from the trees nearby: pick a tree cell by its weight, then a point in it.
			if ((FrameFlags & FrameFlagTrees) && Hash(seed, 5) >= Params2.x) {
				uint cell = FindTreeCell(Hash(seed, 6));
				float2 xy = TreeGrid.xy + (float2(cell & 15u, cell >> 4) + float2(Hash(seed, 7), Hash(seed, 8))) * TreeGrid.w;
				if (distance(xy, camera.xy) < Params.x) {
					position = float3(xy, TreeBaseZ[cell >> 2][cell & 3] + lerp(350.0, 1100.0, height));
					needleShare = TreeNeedle[cell >> 2][cell & 3];
				}
			}
			// Under conifers the falling foliage is dead needles.
			if (Hash(seed, 12) < needleShare) {
				type = TypeNeedle;
				motion = GetMotion(type, seed);
			}
		} else if (type == TypePetal) {
			position.z += lerp(0.0, 700.0, height);
		} else {
			position.z += lerp(-80.0, 400.0, height);
		}

		float3 wind = SampleWind(position.xy);
		particle.Position = position;
		particle.Age = 0.0;
		particle.Velocity = float3(wind.xy * motion.windCoupling, -motion.fallSpeed * 0.5);
		float lifetime = (type == TypeLeaf || type == TypeNeedle) ? lerp(9.0, 15.0, Hash(seed, 9)) : (type == TypePollen ? lerp(6.0, 11.0, Hash(seed, 9)) : (type == TypePetal ? lerp(8.0, 13.0, Hash(seed, 9)) : lerp(8.0, 14.0, Hash(seed, 9))));
		particle.Lifetime = lifetime;
		particle.Color = 0.0;
		particle.Alpha = 0.0;
		particle.Packed = PackAlbedo(GetAlbedo(type, seed, position)) | (type << 24);
		particle.Seed = seed;
		particle.Spin = Hash(seed, 10) * TAU;
		float size = type == TypeNeedle ? lerp(1.6, 2.4, Hash(seed, 15)) : type == TypeLeaf ? lerp(2.6, 4.4, Hash(seed, 15)) : (type == TypePetal ? lerp(1.4, 2.2, Hash(seed, 15)) : (type == TypePollen ? lerp(0.35, 0.7, Hash(seed, 15)) : lerp(1.6, 2.8, Hash(seed, 15))));
		particle.Size = size * Params.y;
	}

	// Whether the particle just passed behind the visible surface at its pixel, and where that surface is.
	// behind: how far behind the surface it is (negative in front). Off screen it is never behind anything.
	bool ProjectOnScene(float3 positionRel, out float behind, out float3 surfaceRel)
	{
		behind = -1e6;
		surfaceRel = positionRel;
		float4 clip = mul(FrameBuffer::CameraViewProj, float4(positionRel, 1.0));
		if (clip.w <= 1.0)
			return false;
		float2 ndc = clip.xy / clip.w;
		if (any(abs(ndc) >= 1.0))
			return false;
		float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
		int2 pixel = int2(uv * FrameBuffer::DynamicResolutionParams1.xy * SharedData::BufferDim.xy);
		float sceneDepth = SharedData::GetScreenDepth(SceneDepth.Load(int3(pixel, 0)));
		behind = clip.w - sceneDepth;
		surfaceRel = positionRel * (sceneDepth / clip.w);
		return true;
	}

	// The sun's shadow at a point in the air, from this frame's cascades (two taps, like Caustic Light).
	float SampleSunShadow(float3 positionRel)
	{
		if (!(FrameFlags & FrameFlagSunShadow))
			return 1.0;
		DirectionalShadowLightData data = DirectionalShadowLights[0];
		float shadowDepth = SharedData::GetScreenDepth(FrameBuffer::GetShadowDepth(positionRel));
		if (shadowDepth >= data.EndSplitDistances.y)
			return 1.0;
		uint cascade = shadowDepth > data.EndSplitDistances.x ? 1 : 0;
		float3 positionLS = mul(data.ShadowProj[cascade], float4(positionRel + FrameBuffer::CameraPosAdjust.xyz, 1.0)).xyz;
		if (any(positionLS.xy < 0.0) || any(positionLS.xy > 1.0))
			return 1.0;
		uint width, height, slices;
		DirectionalShadowMap.GetDimensions(width, height, slices);
		if (cascade >= slices)
			return 1.0;
		float2 texel = rcp(float2(max(width, 1), max(height, 1)));
		float compare = positionLS.z - 0.002;
		float shadow = DirectionalShadowMap.SampleCmpLevelZero(ShadowSampler, float3(positionLS.xy, cascade), compare).x;
		shadow += DirectionalShadowMap.SampleCmpLevelZero(ShadowSampler, float3(positionLS.xy + texel, cascade), compare).x;
		return shadow * 0.5;
	}

	// Leaves reflect the sun on the side facing it and glow through on the other; motes scatter forward.
	float3 Light(uint type, float3 albedoGamma, float3 positionRel, float3 normal)
	{
		float3 albedo = ColorManagement::DiffuseToWorking(albedoGamma);
		float3 lightDirection = SharedData::DirLightDirection.xyz;
		float3 viewDirection = normalize(positionRel);
		float3 sun = Color::DirectionalLight(SharedData::DirLightColor.xyz) * SampleSunShadow(positionRel);

		float3 color;
		if (IsFlat(type)) {
			float3 ambient = Color::Ambient(max(0.0, 0.5 * (SharedData::GetAmbient(normal) + SharedData::GetAmbient(-normal))));
			float facingLight = dot(normal, lightDirection);
			float facingView = -dot(normal, viewDirection);
			float lambert = abs(facingLight);
			// Thin leaves pass on a saturated share of the light behind them.
			float3 transmitted = albedo * saturate(albedo * 2.5) * (type == TypePetal ? 0.8 : 0.6);
			float3 response = facingLight * facingView >= 0.0 ? albedo : transmitted;
			color = albedo * ambient + response * lambert * sun;
		} else {
			float3 ambient = Color::Ambient(max(0.0, SharedData::GetAmbient(float3(0.0, 0.0, 1.0))));
			float g = type == TypePollen ? 0.65 : 0.45;
			float cosTheta = dot(viewDirection, lightDirection);
			float denominator = 1.0 + g * g - 2.0 * g * cosTheta;
			float phase = min((1.0 - g * g) / (denominator * sqrt(denominator)), 8.0);
			color = albedo * (ambient + sun * lerp(0.6, phase, 0.7));
		}

		if (FrameFlags & FrameFlagFog) {
			float distanceFactor = saturate(length(positionRel) * FogParams.y - FogParams.x);
			float fogFactor = distanceFactor > 0.0 ? min(FogParams.w, exp2(FogParams.z * log2(distanceFactor))) : 0.0;
			float3 fogColor = lerp(ColorManagement::SRGBToWorking(FogNearColor.xyz), ColorManagement::SRGBToWorking(FogFarColor.xyz), fogFactor);
			color = lerp(color, fogColor, fogFactor);
		}
		return max(color, 0.0);
	}

	void Simulate(inout Particle particle, float3 camera)
	{
		float deltaTime = Params.z;
		float time = Params.w;
		uint type = GetType(particle.Packed);
		uint flags = GetFlags(particle.Packed);
		uint seed = particle.Seed;
		Motion motion = GetMotion(type, seed);
		float3 previous = particle.Position;
		particle.Age += deltaTime;

		float3 behindSurface;
		float behind;
		if (flags & FlagLanded) {
			// Resting: lifts off again if what it lay on moved away (an actor walking off).
			ProjectOnScene(particle.Position - camera, behind, behindSurface);
			if (behind < -100.0 && behind > -1e5)
				flags &= ~FlagLanded;
		} else {
			float3 wind = SampleWind(particle.Position.xy);
			float windSpeed = length(wind.xy);
			float phase = Hash(seed, 20) * TAU;
			float3 target = float3(wind.xy * motion.windCoupling, -motion.fallSpeed);
			target += Turbulence(particle.Position, time, phase) * (motion.turbulence + 0.12 * windSpeed);
			if (motion.swing > 0.0) {
				// Falling leaf: swings side to side and drops fastest through the bottom of each swing.
				float omega = lerp(2.2, 3.6, Hash(seed, 21));
				float swing = particle.Age * omega + phase;
				float swingAngle = Hash(seed, 22) * TAU;
				target.xy += float2(cos(swingAngle), sin(swingAngle)) * cos(swing) * motion.swing;
				target.z *= 0.55 + 0.9 * abs(sin(swing));
			}
			// Gusts lift light particles a little.
			target.z += wind.z * (type == TypeLeaf ? 25.0 : 15.0);
			particle.Velocity = lerp(particle.Velocity, target, 1.0 - exp(-motion.drag * deltaTime));
			particle.Position += particle.Velocity * deltaTime;
			float spinRate = lerp(1.5, 5.0, Hash(seed, 23)) * (Hash(seed, 24) < 0.5 ? -1.0 : 1.0);
			particle.Spin = fmod(particle.Spin + spinRate * deltaTime * (1.0 + 0.004 * windSpeed), TAU);

			// Reaching the ground (or a roof, a branch) where it is on screen.
			if (ProjectOnScene(particle.Position - camera, behind, behindSurface) && behind > 0.5 && behind < 24.0) {
				if (IsFlat(type)) {
					flags |= FlagLanded;
					particle.Position = behindSurface + camera + float3(0.0, 0.0, 1.5);
					particle.Lifetime = min(particle.Lifetime, particle.Age + lerp(2.0, 4.0, Hash(seed, 25)));
				} else {
					particle.Lifetime = min(particle.Lifetime, particle.Age + 0.4);
				}
			}
		}
		if (flags & FlagLanded) {
			particle.Velocity = 0.0;
		} else if (deltaTime > 0.0) {
			particle.Velocity = (particle.Position - previous) / deltaTime;
		}
		particle.Packed = (particle.Packed & 0x0FFFFFFFu) | (flags << 28);

		// Recycled once past its type's reach (where it has faded out), so slots follow the camera.
		float2 offset = particle.Position.xy - camera.xy;
		float reach = Params.x * motion.reach * 1.08;
		bool tooFar = dot(offset, offset) > reach * reach;
		if (particle.Age >= particle.Lifetime || tooFar || particle.Position.z < camera.z - 3000.0 || !all(abs(particle.Position) < 1e9))
			particle.Lifetime = 0.0;
	}

	void Shade(inout Particle particle, float3 camera)
	{
		uint type = GetType(particle.Packed);
		bool landed = (GetFlags(particle.Packed) & FlagLanded) != 0;
		Motion motion = GetMotion(type, particle.Seed);
		float3 positionRel = particle.Position - camera;
		float distanceToCamera = length(positionRel);
		float reach = Params.x * motion.reach;

		float fadeIn = saturate(particle.Age / 0.8);
		float fadeOut = saturate((particle.Lifetime - particle.Age) / (landed ? 1.5 : 1.0));
		float distanceFade = 1.0 - smoothstep(0.7 * reach, reach, distanceToCamera);
		float nearFade = smoothstep(15.0, 60.0, distanceToCamera);
		particle.Alpha = fadeIn * fadeOut * distanceFade * nearFade * motion.opacity;

		float3 tangent, bitangent, normal;
		if (landed)
			GetLandedFrame(particle.Seed, tangent, bitangent, normal);
		else
			GetLeafFrame(particle.Seed, particle.Spin, tangent, bitangent, normal);
		particle.Color = particle.Alpha > 0.0 ? Light(type, UnpackAlbedo(particle.Packed), positionRel, normal) : 0.0;
	}
}

[numthreads(64, 1, 1)] void main(uint3 dispatchID : SV_DispatchThreadID, uint groupIndex : SV_GroupIndex) {
	if (groupIndex == 0)
		groupLiveCount = 0;
	GroupMemoryBarrierWithGroupSync();

	uint index = dispatchID.x;
	bool alive = false;
	if (index < SeasonsParticles::SlotCount) {
		float3 camera = FrameBuffer::CameraPosAdjust.xyz;
		SeasonsParticles::Particle particle = Particles[index];
		if (particle.Lifetime > 0.0)
			SeasonsParticles::Simulate(particle, camera);
		if (particle.Lifetime <= 0.0 && index < SeasonsParticles::ActiveCount)
			SeasonsParticles::Spawn(particle, SeasonsParticles::Mix(index * 0x2C1B3C6Du + SeasonsParticles::FrameSeed), camera);
		if (particle.Lifetime > 0.0) {
			SeasonsParticles::Shade(particle, camera);
			alive = true;
		}
		Particles[index] = particle;
	}

	if (alive)
		InterlockedAdd(groupLiveCount, 1u);
	GroupMemoryBarrierWithGroupSync();
	if (groupIndex == 0 && groupLiveCount > 0)
		InterlockedAdd(LiveCount[0], groupLiveCount);
}
