#ifndef __RAIN_RUNOFF_COMMON_HLSLI__
#define __RAIN_RUNOFF_COMMON_HLSLI__

// Grid constants shared by the simulation and the Lighting shader; mirror RainRunoff::kGridSize and
// RainRunoff::kTexelSize in src/Features/RainRunoff.h.
namespace RainRunoff
{
	static const int GridSize = 512;
	// one water texel of Ice Cover's land map, a quarter of the 128-unit land vertex spacing
	static const float TexelSize = 32.0;
	// water film at which ground counts as fully wet
	static const float DampDepth = 0.25;
	// thinner films than this do not count as flowing
	static const float MinFlowDepth = 0.02;
	// depth at which the flow reaches the speed limit; thinner films are slowed by the ground (Manning, depth^2/3)
	static const float FullSpeedDepth = 1.0;
}

#endif  // __RAIN_RUNOFF_COMMON_HLSLI__
