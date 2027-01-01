#include "Liquid.Pass.hlsli"
#include "Liquid.hlsli"

// HDR screens keep light itself in the picture, ordinary ones keep what the eye sees. The glass works on the latter.
float3 ToEye(float3 c) { return look.w > 0.0 ? pow(max(c, 0.0) / look.w, 1.0 / 2.2) : c; }
float3 ToScreen(float3 c) { return look.w > 0.0 ? pow(max(c, 0.0), 2.2) * look.w : c; }

float4 Behind(float2 at, float softness)
{
	float4 c = soft.SampleLevel(smooth, at * texel.zw, 0);
	[branch]
	if (softness < 0.999)
	{
		c = lerp(sharp.SampleLevel(smooth, at * texel.xy, 0), c, softness);
	}
	return c;
}

float4 main(Pixel input) : SV_Target0
{
	float2 here = input.position.xy, outward;
	float away = LiquidEdge(here - box.xy, box.zw, edge.x, outward);
	float depth = max(-away, 0.0);
	float bezel = edge.z;
	float softness = saturate(look.x * 3.0) * (0.35 + 0.65 * smoothstep(0.1, 1.0, depth / bezel));

	float4 behind;
	[branch]
	if (depth < bezel)
	{
		// The curved rim: look past the edge, each colour a little differently, as in real glass.
		float2 bend = outward * LiquidBend(depth, bezel, edge.w);
		float4 middle = Behind(here - bend, softness);
		behind = float4(Behind(here - bend * 0.95, softness).r, middle.g, Behind(here - bend * 1.05, softness).b, middle.a);
	}
	else
	{
		behind = Behind(here, softness);
	}

	float3 c = LiquidTint(ToEye(behind.rgb), tint, look.y);
	c += LiquidShine(depth, outward, edge.y) * look.z * (1.0 - c * 0.35);

	// Where nothing lies behind, the glass is only its own colour.
	float there = saturate(behind.a);
	float4 glass = float4(ToScreen(lerp(tint.rgb * tint.a, c, there)), there + (1.0 - there) * tint.a);

	// The glass draws its own smooth, round edge. A floating piece also leaves a small shadow around itself.
	float cover = saturate(0.5 - away);
	[branch]
	if (cover < 1.0)
	{
		float near = saturate(1.0 - away / (3.0 * edge.y));
		float4 around = sharp.SampleLevel(smooth, here * texel.xy, 0);
		glass = lerp(float4(around.rgb * (1.0 - stride.w * near * near), around.a), glass, cover);
	}
	return glass;
}
