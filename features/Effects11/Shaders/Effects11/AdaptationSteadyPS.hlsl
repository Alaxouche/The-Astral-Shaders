// Steady Exposure (Effects11 setting): runs between the preset's enbadaptation.fx Downsample and Draw passes and caps
// every cell of the 16x16 luminance at a few times the frame's geometric mean. Adaptation blends the average cell with
// the brightest one (ENB's sensitivity), so the sun or a fire filling a few cells would otherwise drag the exposure
// of the whole frame down. The geometric mean barely moves for a few bright cells (one cell 1000x brighter raises it
// by under 3 percent), so the capped cells keep following the scene from day to night and from outside to inside.

Texture2D<float> TextureCurrent : register(t0);  // 16x16, the preset's Downsample pass

cbuffer SteadyParams : register(b0)
{
	float4 Parameters;  // x = headroom: brightest a cell may be, as a multiple of the geometric mean
};

struct PS_INPUT
{
	float4 pos : SV_POSITION;
	float2 txcoord0 : TEXCOORD0;
};

float4 main(PS_INPUT input) : SV_Target
{
	static const float Floor = 1.0e-5;

	float logSum = 0.0;
	[loop] for (int y = 0; y < 16; y++)
	{
		[loop] for (int x = 0; x < 16; x++)
			logSum += log2(max(TextureCurrent.Load(int3(x, y, 0)), Floor));
	}
	const float geometricMean = exp2(logSum * (1.0 / 256.0));

	const float cell = max(TextureCurrent.Load(int3(int2(input.pos.xy), 0)), 0.0);
	return float4(min(cell, geometricMean * max(Parameters.x, 1.0)), 0.0, 0.0, 1.0);
}
