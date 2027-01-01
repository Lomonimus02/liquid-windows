#include "Liquid.Pass.hlsli"

// One pixel of the small copy is the even average of 4 x 4 pixels of the sharp one.
float4 main(Pixel input) : SV_Target0
{
	float2 middle = input.position.xy * 4.0;
	float4 sum = sharp.SampleLevel(smooth, (middle + float2(-1.0, -1.0)) * texel.xy, 0);
	sum += sharp.SampleLevel(smooth, (middle + float2(1.0, -1.0)) * texel.xy, 0);
	sum += sharp.SampleLevel(smooth, (middle + float2(-1.0, 1.0)) * texel.xy, 0);
	sum += sharp.SampleLevel(smooth, (middle + float2(1.0, 1.0)) * texel.xy, 0);
	return sum * 0.25;
}
