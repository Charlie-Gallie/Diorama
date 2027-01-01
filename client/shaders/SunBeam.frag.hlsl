// The beams of the scene from the sun instead, which is the same for every point in a tile of it. Nothing stands between the sun and
// anything in the tile that is higher up than this, in blocks from the corner of the origin chunk. It only changes with the terrain, so
// it is kept from frame to frame

#include "SceneTrace.hlsli"

// Enough to reach flat ground from where the open air ends. More gains nothing, and with a low sun takes many times as long
static const int maxSunLayers = 4;

bool IsAir(int3 in_block)
{
	const uint entry = TerrainBlock(in_block);

	return (entry & (uint)gpuBlockPatternMask) == 0 || ((entry >> gpuBlockFadeShift) & (uint)gpuBlockFadeMask) == (uint)blockClear;
}

float main(PSInput in_input) : SV_Target
{
	const float3 key = keyDirection.xyz;
	const float blocksPerMetre = (float)voxelsPerMetre / blockVoxels;

	// Too low for any of this to hold
	if (key.y < 0.05f)
	{
		return viewRange;
	}

	// Back from the tile to where its middle meets the plane square to the sun through the corner of the origin chunk
	const float2 along = (in_input.position.xy - float2(scene.sunBeamX.w, scene.sunBeamY.w)) * sunBeamTile * sunBeamTile;
	const float3 middle = (scene.sunBeamX.xyz * along.x + scene.sunBeamY.xyz * along.y) * blocksPerMetre;

	// From far enough up that there is nothing over it, down past all the open air
	const float3 start = middle + key * ((scene.counts.z + 4.0f - middle.y) / key.y);
	const float halfTile = (0.5f * sunBeamTile + 0.002f) * blocksPerMetre;
	const float radius = 1.4143f * halfTile;
	const float clear = FindClearDistance(start, -key, radius, 0.0f, viewRange);

	// Then a layer of blocks at a time, for as long as every block the tile touches in it is air. How far it reaches from its middle
	// where it is cut level
	const float2 levelX = scene.sunBeamX.xz - key.xz * (scene.sunBeamX.y / key.y);
	const float2 levelY = scene.sunBeamY.xz - key.xz * (scene.sunBeamY.y / key.y);
	const float2 reach = halfTile * (abs(levelX) + abs(levelY)) * sunBeamTile + 0.001f;
	int layer = (int)ceil(start.y - key.y * clear + radius);

	for (int taken = 0; taken < maxSunLayers; ++taken)
	{
		const float2 top = middle.xz + key.xz * ((layer - middle.y) / key.y);
		const float2 bottom = top - key.xz / key.y;
		const int2 low = (int2)floor(min(top, bottom) - reach);
		const int2 high = (int2)floor(max(top, bottom) + reach);

		bool isClear = true;

		for (int z = low.y; z <= high.y && isClear; ++z)
		{
			for (int x = low.x; x <= high.x && isClear; ++x)
			{
				isClear = IsAir(int3(x, layer - 1, z));
			}
		}

		if (isClear == false)
		{
			break;
		}

		--layer;
	}

	return (float)layer;
}
