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
	// Leaves the water carried off (Surface Weather leaf litter): the Damp texture keeps the sweep in its integer
	// part, in SweptSteps steps two apart, under the 0 to 1 wetness in the fraction.
	static const float SweptSteps = 255.0;
	// running water this deep and fast, as a share of the speed limit, takes all the leaves
	static const float SweepDepth = 0.3;
	static const float SweepSpeedShare = 0.25;
	// leaves blow back over about ten simulated minutes once the water is gone
	static const float SweptRegrow = 1.0 / 600.0;

	float DecodeSwept(float packed, out float damp)
	{
		const float steps = floor(max(packed, 0.0) * 0.5);
		damp = packed - 2.0 * steps;
		return steps / SweptSteps;
	}

	float EncodeSwept(float swept, float damp)
	{
		return 2.0 * round(saturate(swept) * SweptSteps) + saturate(damp);
	}
}

#endif  // __RAIN_RUNOFF_COMMON_HLSLI__
