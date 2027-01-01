// The liquid glass itself. Written so that the same lines also compile as WebGL (see preview/),
// so what people try in the browser is what Windows draws.
#ifndef LIQUID_HLSLI
#define LIQUID_HLSLI

// Distance to a rounded rectangle (negative inside) and the direction out of it.
float LiquidEdge(float2 p, float2 halfSize, float radius, out float2 outward)
{
	float2 q = abs(p) - halfSize + radius;
	float2 side = float2(p.x < 0.0 ? -1.0 : 1.0, p.y < 0.0 ? -1.0 : 1.0);
	float2 corner = max(q, float2(0.0, 0.0));
	float away = length(corner);
	// Along straight edges the direction still turns softly towards the corners, so no crease shows on the diagonal.
	float2 flat2 = exp(min(q - max(q.x, q.y), 0.0) * 0.35);
	outward = side * (away > 1e-3 ? corner / away : flat2 / length(flat2));
	return away + min(max(q.x, q.y), 0.0) - radius;
}

// How far the picture behind is moved by the curved rim, from Snell's law.
// depth: distance from the edge; bezel: width of the curved part; thick: glass under the curve.
float LiquidBend(float depth, float bezel, float thick)
{
	float s = 1.0 - saturate(depth / bezel);
	float s3 = s * s * s;
	float h = pow(max(1.0 - s3 * s, 1e-4), 0.25);
	float slope = s3 / (h * h * h) * (thick / bezel);
	float sinIn = slope / sqrt(1.0 + slope * slope);
	float sinOut = sinIn / 1.5;
	float tanIn = slope;
	float tanOut = sinOut / sqrt(1.0 - sinOut * sinOut);
	return (0.45 + 0.55 * h) * thick * (tanIn - tanOut) / (1.0 + tanIn * tanOut) * smoothstep(0.0, 0.25, s);
}

// Light caught by the rim: a thin line facing the lamp, a weaker one opposite, and a soft glow inside.
float LiquidShine(float depth, float2 outward, float unit)
{
	float facing = dot(outward, float2(-0.50, -0.866));
	float lit = facing > 0.0 ? facing : -facing * 0.55;
	float thin = exp(-pow(abs(depth - 0.9 * unit) / (0.85 * unit), 2.0));
	float glow = exp(-depth / (5.0 * unit));
	return thin * (0.16 + 0.78 * lit * sqrt(lit)) + glow * 0.16 * lit;
}

// Colour of the glass. Light glass gets milkier over dark places and dark glass gets denser over bright ones,
// so that the text on it stays readable.
float3 LiquidTint(float3 c, float4 tint, float vivid)
{
	float grey = dot(c, float3(0.2126, 0.7152, 0.0722));
	c = max(grey + (c - grey) * vivid, float3(0.0, 0.0, 0.0));
	float need = tint.r > 0.5 ? 1.0 - grey : grey;
	return lerp(c, tint.rgb, saturate(tint.a * (1.0 + 0.9 * saturate(need))));
}

#endif
