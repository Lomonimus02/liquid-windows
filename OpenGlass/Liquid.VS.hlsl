#include "Liquid.Pass.hlsli"

Pixel main(float2 position : POSITION)
{
	Pixel output;
	output.position = float4(position.x / target.x * 2.0 - 1.0, 1.0 - position.y / target.y * 2.0, 0.5, 1.0);
	return output;
}
