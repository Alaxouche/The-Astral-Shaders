#pragma once

#include "Features/Wind/TransientWindImpulse.h"
#include "Features/Wind/WindField.h"
#include "Utils/ColorSpace.h"

struct alignas(16) SharedDataCB
{
	float4 WaterData[25];
	float4 DirLightDirection;
	float4 DirLightColor;
	float4 SunDirection;
	float4 SunColor;
	float4 MasserDirection;
	float4 MasserColor;
	float4 SecundaDirection;
	float4 SecundaColor;
	float4 CameraData;
	float4 BufferDim;
	float Timer;
	uint FrameCount;
	uint FrameCountAlwaysActive;
	uint InInterior;
	uint HasDirectionalShadows;
	uint InMapMenu;
	uint HideSky;
	float MipBias;
	float WaterSystemHeight;  // TES::GetWaterHeight in camera-relative Z; -NI_INFINITY when no water body found
	uint PostWaterComposite;
	uint ResetHistory;
	uint TonemapOwner;
	float4 AmbientSHR;
	float4 AmbientSHG;
	float4 AmbientSHB;
	float4 HDRData;  // xyz + menu scene encoding in w — see HDRDisplay::GetSharedDataHDR
	float PreExposure = 1.0f;
	float RcpPreExposure = 1.0f;
	float PreviousPreExposure = 1.0f;
	float PreExposureHistoryRatio = 1.0f;
	// Wind field (Open Shaders layout), filled from Wind::GetSharedWindData; mirrored in SharedData.hlsli.
	WindField::WindTuning WindFieldTuning;
	float4 WindFieldAmbient;  // xyz: selected mean weather velocity, w: accumulated gust travel
	float4 WindFieldPreviousAmbient;
	WindField::Field WindFieldCurrent;
	WindField::Field WindFieldPrevious;
	WindField::Field WindFieldTransition;
	WindField::Field WindFieldPreviousTransition;
	float4 WindFieldTransitionData;  // x/y: current/previous blend, z: gust advection speed in units/s, w: reserved
	float4 WindFieldSpringDebug;     // xy: field minimum, z: field size, w: maximum tilt radians
	std::array<uint32_t, 4> WindFieldActiveCounts;
	std::array<WindField::TransientWindSource, WindField::kTransientImpulseCapacity> WindFieldTransientImpulses;
	std::array<WindField::TransientWindSource, WindField::kTransientImpulseCapacity> WindFieldPreviousTransientImpulses;
};
STATIC_ASSERT_ALIGNAS_16(SharedDataCB);

struct SharedLighting
{
	const RE::NiLight* directionalLight = nullptr;
	Util::ColorSpace::LightColor directional;
	Util::ColorSpace::LightColor sun;
	Util::ColorSpace::LightColor masser;
	Util::ColorSpace::LightColor secunda;
};
