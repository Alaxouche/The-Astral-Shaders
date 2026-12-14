// GPU-Driven Statics: instanced Lighting and Utility vertex shaders (GPU_INSTANCED).
//
// One draw covers every instance of a group of identical static passes. The engine set PerGeometry
// for the group's first pass; every other instance carries its own camera-relative World and
// PreviousWorld rows, built on the CPU exactly as the engine builds them, so each instance reaches
// the same depth bit for bit as the engine's own draw would. Instance 0 keeps the engine's constants.
// Where the engine gave instance 0 PreviousWorld = World (geometry it does not track as moving), every
// instance does the same: a stale previousWorld would hand the upscaler motion vectors from nowhere.
//
// Included after the PerGeometry cbuffer. From here on World and PreviousWorld name the
// instance's matrices; GpuInstancing_Setup must run first in main.
// Utility.hlsl (depth prepass) defines GPU_INSTANCED_WORLD4X4 first: its World is a row_major
// float4x4 whose last row is (0, 0, 0, 1), and it has no PreviousWorld.
// Mirrors GpuDrivenStatics::GpuInstance and the slots in GpuDrivenStatics/Instancing.cpp.

struct GpuInstanceData
{
	float4 World0;
	float4 World1;
	float4 World2;
	float4 PreviousWorld0;
	float4 PreviousWorld1;
	float4 PreviousWorld2;
};

StructuredBuffer<GpuInstanceData> GpuInstances : register(t125);

cbuffer GpuInstanceBatch : register(b7)
{
	uint GpuInstanceBase;   // the group's first instance in GpuInstances
	uint GpuInstanceCount;  // instances in the group
	uint GpuInstancePreviousIsWorld;  // the engine drew the first instance with PreviousWorld = World
	uint GpuInstancePad;
};

#if defined(GPU_INSTANCED_WORLD4X4)
static float4x4 gGpuInstanceWorld;

void GpuInstancing_Setup(uint a_instanceID)
{
	gGpuInstanceWorld = World;
	if (a_instanceID != 0) {
		const GpuInstanceData instance = GpuInstances[GpuInstanceBase + a_instanceID];
		gGpuInstanceWorld = float4x4(instance.World0, instance.World1, instance.World2, float4(0.0, 0.0, 0.0, 1.0));
	}
}

#	define World gGpuInstanceWorld
#else
static float3x4 gGpuInstanceWorld;
static float3x4 gGpuInstancePreviousWorld;

void GpuInstancing_Setup(uint a_instanceID)
{
	gGpuInstanceWorld = World;
	gGpuInstancePreviousWorld = PreviousWorld;
	if (a_instanceID != 0) {
		const GpuInstanceData instance = GpuInstances[GpuInstanceBase + a_instanceID];
		gGpuInstanceWorld = float3x4(instance.World0, instance.World1, instance.World2);
		gGpuInstancePreviousWorld = GpuInstancePreviousIsWorld != 0 ? gGpuInstanceWorld : float3x4(instance.PreviousWorld0, instance.PreviousWorld1, instance.PreviousWorld2);
	}
}

#	define World gGpuInstanceWorld
#	define PreviousWorld gGpuInstancePreviousWorld
#endif
