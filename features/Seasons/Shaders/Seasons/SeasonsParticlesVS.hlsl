// One quad per particle slot (4-vertex strip, instanced). Leaves and petals are real tumbling planes, so they
// flash and thin out as they turn; pollen and seeds face the camera.

#include "Common/FrameBuffer.hlsli"
#include "Seasons/SeasonsParticles.hlsli"

StructuredBuffer<SeasonsParticles::Particle> Particles : register(t0);

struct VS_OUTPUT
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

VS_OUTPUT main(uint vertexID : SV_VertexID, uint instanceID : SV_InstanceID)
{
	VS_OUTPUT output = (VS_OUTPUT)0;
	output.Position = float4(2.0, 2.0, 2.0, 1.0);

	if (instanceID >= SeasonsParticles::SlotCount)
		return output;
	SeasonsParticles::Particle particle = Particles[instanceID];
	if (particle.Lifetime <= 0.0 || particle.Alpha <= 1e-3)
		return output;

	uint type = SeasonsParticles::GetType(particle.Packed);
	bool landed = (SeasonsParticles::GetFlags(particle.Packed) & SeasonsParticles::FlagLanded) != 0;
	bool flat = SeasonsParticles::IsFlat(type);

	float3 center = particle.Position - FrameBuffer::CameraPosAdjust.xyz;
	float4 centerClip = mul(FrameBuffer::CameraViewProj, float4(center, 1.0));
	if (centerClip.w <= 1.0)
		return output;

	// Keep at least a pixel or so on screen and spread the same coverage over it, so distant particles shimmer less.
	float size = particle.Size;
	float alpha = particle.Alpha;
	float pixels = size * abs(FrameBuffer::CameraProj[1][1]) * 0.5 * SeasonsParticles::Params2.w / centerClip.w;
	float grow = max(1.0, (flat ? 1.2 : 1.6) / max(pixels, 1e-3));
	size *= grow;
	alpha /= grow * grow;

	float2 corner = float2(vertexID & 1u, vertexID >> 1u) * 2.0 - 1.0;
	float3 axisX, axisY;
	if (flat) {
		float3 normal;
		if (landed)
			SeasonsParticles::GetLandedFrame(particle.Seed, axisX, axisY, normal);
		else
			SeasonsParticles::GetLeafFrame(particle.Seed, particle.Spin, axisX, axisY, normal);
		axisX *= type == SeasonsParticles::TypeLeaf ? 0.8 : (type == SeasonsParticles::TypeNeedle ? 0.3 : 0.7);
	} else {
		float3 right = FrameBuffer::ViewToWorld(float3(1.0, 0.0, 0.0), false);
		float3 up = FrameBuffer::ViewToWorld(float3(0.0, 1.0, 0.0), false);
		float s, c;
		sincos(particle.Spin, s, c);
		axisX = right * c + up * s;
		axisY = up * c - right * s;
	}

	float3 positionWS = center + (axisX * corner.x + axisY * corner.y) * size;
	output.Position = mul(FrameBuffer::CameraViewProj, float4(positionWS, 1.0));
	output.ViewDepth = output.Position.w;
	output.TexCoord = corner;
	output.Color = float4(particle.Color, alpha);
	output.PackedSeed = uint2(particle.Packed, particle.Seed);
	output.Softness = flat ? (landed ? 1.0 : 2.0) : max(6.0, size * 2.0);

	// Motion: where this corner was last frame, relative to last frame's camera.
	float3 cameraMovement = FrameBuffer::CameraPosAdjust.xyz - FrameBuffer::CameraPreviousPosAdjust.xyz;
	output.CurrentClip = mul(FrameBuffer::CameraViewProjUnjittered, float4(positionWS, 1.0));
	output.PreviousClip = mul(FrameBuffer::CameraPreviousViewProjUnjittered, float4(positionWS + cameraMovement - particle.Velocity * SeasonsParticles::Params.z, 1.0));
	return output;
}
