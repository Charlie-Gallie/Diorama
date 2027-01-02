// Draws one block by itself, for the corner of the screen that shows what the player holds.
// It follows rays through the voxels of the block, as the scene does, but at the full resolution of the window.

#include "Color.hlsli"
#include "SceneShared.hlsli"

cbuffer HeldBlockData : register(b0, space3)
{
	HeldBlockConstants held;
};

// Both are laid out as SceneTrace.hlsli describes.
Texture3D<uint> blockPatterns : register(t0, space2);
StructuredBuffer<float4> blockColors : register(t1, space2);

struct PSInput
{
	float4 position : SV_Position;
	float2 uv : TEXCOORD0;
};

struct Hit
{
	uint material;
	float3 normal;
	float3 position;
};

// Rays for each pixel along each side, which smooths the edges.
static const int SAMPLES = 3;

// Half of the picture's height in blocks, which leaves some room around the block.
static const float HALF_EXTENT = 1.1f;

// The panel behind the block, without which grass could not be seen in front of grass.
static const float PANEL_OPACITY = 0.45f;
static const float PANEL_CORNER = 0.2f;

// Towards the light. High, and from the left of the picture, so the three visible sides are all different.
static const float3 TO_LIGHT = normalize(float3(-0.35f, 1.0f, 0.75f));
static const float SUN = 1.3f;
static const float SKY = 0.5f;
static const float GROUND = 0.2f;

// Crossing a block diagonally passes this many voxels at most.
static const int MAX_STEPS = 3 * blockVoxels + 2;

// A material of the pattern, or 0 for air.
uint GetMaterial(int3 in_voxel)
{
	const int last = blockVoxels - 1;

	if (any(in_voxel < 0) || any(in_voxel > last))
	{
		return 0;
	}

	const int turns = held.pattern.y;
	int3 voxel = in_voxel;

	if (turns == 1)
	{
		voxel = int3(in_voxel.z, in_voxel.y, last - in_voxel.x);
	}
	else if (turns == 2)
	{
		voxel = int3(last - in_voxel.x, in_voxel.y, last - in_voxel.z);
	}
	else if (turns == 3)
	{
		voxel = int3(last - in_voxel.z, in_voxel.y, in_voxel.x);
	}

	const int pattern = held.pattern.x;
	const int3 tile = int3(
		pattern % patternTiles,
		(pattern / patternTiles) % patternTiles,
		pattern / (patternTiles * patternTiles)
	);

	return blockPatterns.Load(int4(tile * blockVoxels + voxel, 0));
}

// Follows a ray through the block, in voxels from its corner. The material is 0 if it meets nothing.
Hit Trace(float3 in_origin, float3 in_direction)
{
	Hit hit = (Hit)0;

	const float3 perVoxel = 1.0f / in_direction;
	const float3 toLow = -in_origin * perVoxel;
	const float3 toHigh = ((float)blockVoxels - in_origin) * perVoxel;
	const float3 enters = min(toLow, toHigh);
	const float3 leaves = max(toLow, toHigh);
	const float enter = max(max(enters.x, enters.y), max(enters.z, 0.0f));
	const float leave = min(leaves.x, min(leaves.y, leaves.z));

	if (enter >= leave)
	{
		return hit;
	}

	const float3 start = in_origin + in_direction * enter;
	const int3 way = int3(sign(in_direction));
	int3 voxel = clamp(int3(floor(start)), 0, blockVoxels - 1);
	float3 next = ((float3)voxel + max((float3)way, 0.0f) - in_origin) * perVoxel;
	float3 crossed = step(enter, enters) * step(0.0f, enters);
	float distance = enter;

	for (int index = 0; index < MAX_STEPS; ++index)
	{
		const uint material = GetMaterial(voxel);

		if (material != 0)
		{
			hit.material = material;
			hit.normal = -normalize(crossed * (float3)way + float3(0.0f, 0.0001f, 0.0f) * (float)way.y);
			hit.position = in_origin + in_direction * distance;
			return hit;
		}

		distance = min(next.x, min(next.y, next.z));

		if (distance >= leave)
		{
			return hit;
		}

		// Only one axis at a time, so that a ray through an edge cannot slip between two voxels.
		crossed = next.x <= distance ? float3(1, 0, 0) : (next.y <= distance ? float3(0, 1, 0) : float3(0, 0, 1));
		voxel += int3(crossed) * way;
		next += crossed * abs(perVoxel);
	}

	return hit;
}

// How much of a pixel the panel behind the block covers. The place is from -1 to 1 across it.
float GetPanelCoverage(float2 in_place, float in_pixel)
{
	const float2 fromCorner = abs(in_place) - (1.0f - PANEL_CORNER);
	const float outside = length(max(fromCorner, 0.0f)) + min(max(fromCorner.x, fromCorner.y), 0.0f) - PANEL_CORNER;

	return saturate(0.5f - outside / in_pixel);
}

float4 main(PSInput in_input) : SV_Target
{
	// From a corner and above, which is how the camera starts out. Directions have a length of 1.
	const float3 right = float3(0.70711f, 0.0f, 0.70711f);
	const float3 forward = float3(0.61237f, -0.5f, -0.61237f);
	const float3 up = float3(0.35355f, 0.86603f, -0.35355f);

	const float2 pixel = float2(ddx(in_input.uv.x), ddy(in_input.uv.y));
	float4 sum = 0.0f;

	for (int index = 0; index < SAMPLES * SAMPLES; ++index)
	{
		const float2 offset = (float2(index % SAMPLES, index / SAMPLES) + 0.5f) / (float)SAMPLES - 0.5f;
		const float2 place = ((in_input.uv + offset * pixel) * 2.0f - 1.0f) * float2(HALF_EXTENT, -HALF_EXTENT);
		const float3 origin = (0.5f + right * place.x + up * place.y - forward * 2.0f) * (float)blockVoxels;
		const Hit hit = Trace(origin, forward);

		if (hit.material == 0)
		{
			continue;
		}

		const bool isLit = Trace(hit.position + hit.normal * 0.01f, TO_LIGHT).material == 0;
		const float sun = isLit ? SUN * max(dot(hit.normal, TO_LIGHT), 0.0f) : 0.0f;
		const float ambient = lerp(GROUND, SKY, hit.normal.y * 0.5f + 0.5f);
		const uint color = (uint)(held.pattern.x / patternsInGroup * (patternColours * patternRuns)) + hit.material;

		sum += float4(blockColors[color].rgb * (sun + ambient), 1.0f);
	}

	const float coverage = sum.a / (float)(SAMPLES * SAMPLES);

	const float3 color = LinearToSrgb(TonemapAces(sum.rgb / max(sum.a, 1.0f)));
	const float panel = GetPanelCoverage(in_input.uv * 2.0f - 1.0f, 2.0f * pixel.x) * PANEL_OPACITY;

	// The panel is black, so all it adds is how much it hides.
	return float4(color * coverage, coverage + panel * (1.0f - coverage));
}
