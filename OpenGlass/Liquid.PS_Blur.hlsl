#include "Liquid.Pass.hlsli"

// One direction of the blur, on the small copy.
float4 main(Pixel input) : SV_Target0
{
	float2 here = input.position.xy / target;
	float narrow = -0.5 / (stride.z * stride.z);
	float4 sum = sharp.SampleLevel(smooth, here, 0);
	float total = 1.0;
	[unroll]
	for (int i = 1; i <= 9; i += 2)
	{
		// Two neighbours with one read: the hardware mixes them when asked for a point in between.
		float a = exp(narrow * i * i), b = exp(narrow * (i + 1) * (i + 1)), both = a + b;
		float2 away = stride.xy * (i + b / max(both, 1e-9));
		sum += both * (sharp.SampleLevel(smooth, here + away, 0) + sharp.SampleLevel(smooth, here - away, 0));
		total += 2.0 * both;
	}
	return sum / total;
}
