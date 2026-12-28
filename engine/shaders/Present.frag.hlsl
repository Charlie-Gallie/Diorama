cbuffer PresentData : register(b0, space3)
{
	float4 sceneSize; // xy scene texture size in texels, z exposure, w 1 when the scene is a debug view to show as it is
	float4 outputSize; // xy window size in pixels, z vignette strength
};

Texture2D sceneTexture : register(t0, space2);
SamplerState sceneSampler : register(s0, space2);

struct PSInput
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

// Narkowicz's fit of the ACES curve. It takes linear light of any magnitude and maps it into
// 0..1, rolling the highlights off instead of clipping them, which is what keeps the warm key
// warm where it is brightest rather than flattening it to white.
// Swappable for AgX later - that is a longer curve with less hue shift at the top end
float3 TonemapAces(float3 in_colour)
{
	const float a = 2.51f;
	const float b = 0.03f;
	const float c = 2.43f;
	const float d = 0.59f;
	const float e = 0.14f;

	return saturate((in_colour * (a * in_colour + b)) / (in_colour * (c * in_colour + d) + e));
}

// The scene is lit in linear, but the swapchain is a UNORM format, so the result has to be
// encoded to be displayed. It happens here rather than in the scene pass so the scene target can
// hold unbounded linear light, and here rather than on an sRGB swapchain because ImGui draws its
// own already-encoded colours into the same target and would otherwise be corrected twice
float3 LinearToSrgb(float3 in_colour)
{
	const float3 low = in_colour * 12.92f;
	const float3 high = 1.055f * pow(abs(in_colour), 1.0f / 2.4f) - 0.055f;

	return select(in_colour <= 0.0031308f, low, high);
}

// A well mixed integer hash (Chris Wellons' lowbias32), so neighbouring texels get unrelated values
uint Hash(uint in_value)
{
	in_value ^= in_value >> 16;
	in_value *= 0x7feb352du;
	in_value ^= in_value >> 15;
	in_value *= 0x846ca68bu;
	in_value ^= in_value >> 16;

	return in_value;
}

// The swapchain holds 8 bits a channel, and a slow gradient like the sky moves less than one of
// those steps over a dozen or more pixels, so rounding turns it into visible bands. Half a step of
// noise either way makes the rounding go up or down in proportion to where the value really lies,
// which dissolves the band edges into grain too faint to see.
// Keyed on the internal texel so the grain follows the pixel-art grid, and static so it cannot shimmer
float3 DitherToEightBit(float3 in_colour, int2 in_texel)
{
	const uint hash = Hash((uint)in_texel.x + Hash((uint)in_texel.y));
	const float noise = (float)(hash >> 8) / 16777216.0f - 0.5f;

	return in_colour + noise / 255.0f;
}

// One texel, exposed and tonemapped. A debug view such as the heatmap is already a colour scale,
// which exposure and the curve would bend
float3 MappedTexel(int2 in_texel)
{
	const int2 size = (int2)sceneSize.xy;
	const float3 scene = sceneTexture.Load(int3(clamp(in_texel, int2(0, 0), size - 1), 0)).rgb;

	if (sceneSize.w > 0.5f)
	{
		return saturate(scene);
	}

	// Darkens the light before the curve, as a lens would, so the corners keep their colour. Full
	// strength is only reached in the very corners, whatever the window's shape
	const float2 fromMiddle = ((float2)in_texel + 0.5f) / sceneSize.xy * 2.0f - 1.0f;
	const float vignette = 1.0f - outputSize.z * smoothstep(0.3f, 1.0f, dot(fromMiddle, fromMiddle) * 0.5f);

	return TonemapAces(scene * sceneSize.z * vignette);
}

float4 main(PSInput in_input) : SV_Target
{
	// Nearest neighbour, except in the one screen pixel that straddles the edge between two texels,
	// which takes each in proportion to how much of it each covers. By any ratio that keeps every
	// texel the same apparent size, where plain nearest neighbour at 1.5x would draw texels one and
	// two pixels wide in turn and make them shimmer as the camera moves. At a whole-number scale
	// the weights all come out 0 or 1, so 2x and 3x stay exactly as sharp as a plain fetch.
	//
	// Worked in texel units. A screen pixel spans pixelSize texels, and the box from its left edge
	// to its right edge decides how much of the texel to the right of a boundary it covers
	const float2 pixelSize = min(sceneSize.xy / outputSize.xy, 1.0f);
	const float2 position = in_input.uv * sceneSize.xy - 0.5f * pixelSize;
	const float2 first = floor(position);
	const float2 weight = saturate((position - first - (1.0f - pixelSize)) / pixelSize);

	const int2 texel = (int2)first;

	// Tonemapped before blending rather than after, so a whole texel comes out exactly as it did
	// with a plain fetch and only the edge pixels are a mixture. Blended in linear light, since an
	// edge pixel shows the light from both texels at once
	const float3 top = lerp(MappedTexel(texel), MappedTexel(texel + int2(1, 0)), weight.x);
	const float3 bottom = lerp(MappedTexel(texel + int2(0, 1)), MappedTexel(texel + int2(1, 1)), weight.x);
	const float3 mapped = lerp(top, bottom, weight.y);

	// Dithered last, once the value is in the encoding that actually gets rounded
	return float4(DitherToEightBit(LinearToSrgb(mapped), (int2)floor(in_input.uv * sceneSize.xy)), 1.0f);
}
