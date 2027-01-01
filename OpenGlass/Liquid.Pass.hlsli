// What every step of the liquid glass shares. Mirrors CLiquidRealizer::Constants.
#ifndef LIQUID_PASS_HLSLI
#define LIQUID_PASS_HLSLI

cbuffer LiquidConstants : register(b0)
{
	float4 box;       // centre and half size of the piece of glass, in pixels
	float4 edge;      // corner radius, screen scale, width of the curved rim, thickness under it
	float4 tint;      // colour and how strong it is
	float4 look;      // frost, vividness, rim light, HDR white (0 on ordinary screens)
	float4 texel;     // 1 / size of the sharp copy, 1 / (4 * size of the small copy)
	float4 stride;    // blur direction in texture units, blur width, shadow around a floating piece
	float2 target;    // size of what is being drawn into
	float2 unused;
};

Texture2D<float4> sharp : register(t0);
Texture2D<float4> soft : register(t1);
SamplerState smooth : register(s0);

struct Pixel
{
	float4 position : SV_Position;
};

#endif
