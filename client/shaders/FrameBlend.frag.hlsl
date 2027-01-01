// Settles detail finer than a pixel, such as thatch or cobbles seen from far off, which otherwise lands on
// whole pixels in a pattern of its own and crawls as the camera moves (a moire).
//
// The scene shader aims each frame's rays at one of four places in every pixel. This blends each frame into the
// few before it, following each surface back to where it was on screen. Only a few, so the picture stays sharp
// while the camera moves and has settled before anyone could see it settling

#include "SceneShared.hlsli"

cbuffer BlendData : register(b0, space3)
{
	float4 sceneSize; // xy size in texels, z how much of the frames before to keep, w the same for a surface that has not changed

	// This frame's camera, with the last three scaled so they add up to a ray through the view
	float4 position;
	float4 right;
	float4 up;
	float4 forward;

	// The camera of the frame before. w is how far the view reaches along that axis, one unit ahead
	float4 lastPosition;
	float4 lastRight;
	float4 lastUp;
	float4 lastForward;
};

[[vk::combinedImageSampler]] Texture2D sceneTexture : register(t0, space2);
[[vk::combinedImageSampler]] SamplerState sceneSampler : register(s0, space2);
[[vk::combinedImageSampler]] Texture2D historyTexture : register(t1, space2);
[[vk::combinedImageSampler]] SamplerState historySampler : register(s1, space2);

struct PSInput
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

struct Texel
{
	float3 colour;
	float distance;
	bool isInstance;
};

// Bright light counts for less, or a single glint would outweigh everything else a pixel has seen
float3 Compress(float3 in_colour)
{
	return in_colour / (1.0f + max(in_colour.r, max(in_colour.g, in_colour.b)));
}

float3 Expand(float3 in_colour)
{
	return in_colour / max(1.0f - max(in_colour.r, max(in_colour.g, in_colour.b)), 0.0001f);
}

Texel LoadTexel(int2 in_texel)
{
	const float4 scene = sceneTexture.Load(int3(clamp(in_texel, int2(0, 0), (int2)sceneSize.xy - 1), 0));

	Texel texel;
	texel.colour = Compress(scene.rgb);
	texel.isInstance = scene.a >= instanceDistance;
	texel.distance = scene.a - (texel.isInstance ? instanceDistance : 0.0f);

	return texel;
}

// Catmull-Rom from five bilinear samples. Plain bilinear would blur the picture a little more every frame
// the camera moves
float3 SampleHistory(float2 in_uv)
{
	const float2 texel = in_uv * sceneSize.xy;
	const float2 centre = floor(texel - 0.5f) + 0.5f;
	const float2 f = texel - centre;

	const float2 w0 = f * (-0.5f + f * (1.0f - 0.5f * f));
	const float2 w1 = 1.0f + f * f * (-2.5f + 1.5f * f);
	const float2 w2 = f * (0.5f + f * (2.0f - 1.5f * f));
	const float2 w3 = f * f * (-0.5f + 0.5f * f);
	const float2 w12 = w1 + w2;

	const float2 uv0 = (centre - 1.0f) / sceneSize.xy;
	const float2 uv12 = (centre + w2 / w12) / sceneSize.xy;
	const float2 uv3 = (centre + 2.0f) / sceneSize.xy;

	float4 total = float4(historyTexture.SampleLevel(historySampler, uv12, 0.0f).rgb, 1.0f) * (w12.x * w12.y);
	total += float4(historyTexture.SampleLevel(historySampler, float2(uv12.x, uv0.y), 0.0f).rgb, 1.0f) * (w12.x * w0.y);
	total += float4(historyTexture.SampleLevel(historySampler, float2(uv0.x, uv12.y), 0.0f).rgb, 1.0f) * (w0.x * w12.y);
	total += float4(historyTexture.SampleLevel(historySampler, float2(uv3.x, uv12.y), 0.0f).rgb, 1.0f) * (w3.x * w12.y);
	total += float4(historyTexture.SampleLevel(historySampler, float2(uv12.x, uv3.y), 0.0f).rgb, 1.0f) * (w12.x * w3.y);

	return max(total.rgb / total.a, 0.0f);
}

float4 main(PSInput in_input) : SV_Target
{
	const int2 texel = (int2)in_input.position.xy;

	const Texel middle = LoadTexel(texel);
	const float3 current = middle.colour;
	const bool isInstance = middle.isInstance;

	// The range of colours around the pixel, and their average
	float3 lowest = current;
	float3 highest = current;
	float3 around = current;
	float nearest = middle.distance;

	bool isByInstance = isInstance;

	for (int y = -1; y <= 1; ++y)
	{
		for (int x = -1; x <= 1; ++x)
		{
			if (x == 0 && y == 0)
			{
				continue;
			}

			const Texel beside = LoadTexel(texel + int2(x, y));
			const float3 colour = beside.colour;
			lowest = min(lowest, colour);
			highest = max(highest, colour);

			around += colour;

			// The edge of something moves with it rather than with what is behind it
			nearest = min(nearest, beside.distance);
			isByInstance = isByInstance || beside.isInstance;
		}
	}

	// Where what this pixel shows was on screen the frame before
	const float2 ndc = float2(in_input.uv.x * 2.0f - 1.0f, 1.0f - in_input.uv.y * 2.0f);
	const float3 direction = normalize(forward.xyz + ndc.x * right.xyz + ndc.y * up.xyz);
	const float3 fromLast = position.xyz + direction * nearest - lastPosition.xyz;

	const float ahead = dot(fromLast, lastForward.xyz);
	const float2 lastNdc = float2(dot(fromLast, lastRight.xyz) / lastRight.w, dot(fromLast, lastUp.xyz) / lastUp.w) / ahead;
	const float2 lastUv = float2(lastNdc.x * 0.5f + 0.5f, 0.5f - lastNdc.y * 0.5f);

	// Left for the next frame, to tell whether it is still looking at the same thing. Negative for an instance
	const float reached = isInstance ? -nearest : nearest;

	if (sceneSize.z <= 0.0f || ahead <= 0.0f || any(lastUv < 0.0f) || any(lastUv > 1.0f))
	{
		return float4(Expand(current), reached);
	}

	const bool isViewMoving = length((lastUv - in_input.uv) * sceneSize.xy) > 0.25f;

	const float distanceThen = length(fromLast);
	const int2 lastTexel = (int2)floor(lastUv * sceneSize.xy - 0.5f + 0.001f);

	// The four around it in one fetch, aimed at the corner they share
	const float4 there = historyTexture.GatherAlpha(historySampler, (float2)(lastTexel + 1) / sceneSize.xy);

	const bool wasInstance = any(there < 0.0f);
	const bool isSameSurface = isInstance == false && all(abs(abs(there) - distanceThen) < distanceThen * 0.02f);

	// Something that was here and has moved off would leave a trail. While nothing moves, the edge of an
	// instance is in and out of the pixels along it, and those have to go on being smoothed
	if (wasInstance && isInstance == false && (isViewMoving || isByInstance == false))
	{
		return float4(Expand(current), reached);
	}

	// An instance is followed as if it stood still, which is wrong for one that moves along with the camera,
	// so less is kept of it whenever the view is moving
	const float kept = isInstance && isViewMoving ? min(sceneSize.z, 0.5f) : sceneSize.z;

	// There is nothing to filter while the view is still
	const bool isInPlace = all(abs((lastUv - in_input.uv) * sceneSize.xy) < 0.01f);
	float3 history = Compress(isInPlace ? historyTexture.Load(int3(texel, 0)).rgb : SampleHistory(lastUv));

	// The same surface in the same light can be trusted as it is. One ray a pixel often misses a thin line, and
	// cutting that out of the history for not being around the pixel now is what brings the pattern back
	bool isTrusted = isSameSurface;

	// A shadow passing over or a wall fading changes the light without the surface having moved, which shows in
	// the average of an area
	if (isTrusted)
	{
		float3 aroundThen = 0.0f;

		for (int tap = 0; tap < 4; ++tap)
		{
			const float2 offset = float2(tap & 1, tap >> 1) * 1.5f - 0.75f;
			aroundThen += Compress(historyTexture.SampleLevel(historySampler, lastUv + offset / sceneSize.xy, 0.0f).rgb) * 0.25f;
		}

		const float3 aroundNow = around / 9.0f;
		const float3 change = abs(aroundNow - aroundThen) / max(max(aroundNow, aroundThen), 0.02f);

		isTrusted = max(change.r, max(change.g, change.b)) < 0.25f;
	}

	// Anything else is kept to the range of colours around the pixel now, so nothing is left behind
	if (isTrusted == false)
	{
		history = clamp(history, lowest, highest);
	}

	return float4(Expand(lerp(current, history, isTrusted ? max(kept, sceneSize.w) : kept)), reached);
}
