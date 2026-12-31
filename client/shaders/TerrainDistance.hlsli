// Works out each air block's distance to the nearest solid block, along whichever axis is furthest and capped at
// blockDistanceLimit, for a box of the resident terrain. It runs as three passes, one per axis, because the distance in
// a cube is the largest of the distances along each axis:
//
//   x  reads the block entries and writes, for each block, the distance along x alone
//   y  reads that and writes the smallest max(k, value k blocks away along y)
//   z  does the same along z and writes the result into the blocks' entries
//
// The passes before z cover the box plus the limit along the axes still to come, so z sees everything it needs, and a
// block more along the others, as z also notes which neighbours are air.
//
// A block that is clear counts as air, and one that has only just gone does not. So a distance is never too far, and the walls
// of a room can come and go without any of this running again.
//
// Each file that includes this defines DISTANCE_PASS as 0, 1 or 2 first

#include "TerrainPass.hlsli"

static const int blockDistanceLimit = 15;

// SDL_GPU binds a texture a compute shader only reads as a sampled image, so it is declared as one and
// read with Load like the scene's volumes
#if DISTANCE_PASS == 0
[[vk::binding(0, 0)]] Texture3D<uint> terrainBlocks;
[[vk::image_format("r32ui")]] [[vk::binding(0, 1)]] RWTexture3D<uint> fieldOut;
#elif DISTANCE_PASS == 1
[[vk::binding(0, 0)]] Texture3D<uint> fieldIn;
[[vk::image_format("r32ui")]] [[vk::binding(0, 1)]] RWTexture3D<uint> fieldOut;
#else
[[vk::binding(0, 0)]] Texture3D<uint> fieldIn;
[[vk::image_format("r32ui")]] [[vk::binding(0, 1)]] RWTexture3D<uint> terrainBlocks;
#endif

uint3 ScratchTexel(int3 in_block)
{
	return uint3(in_block - terrainPass.scratchMin.xyz);
}

#if DISTANCE_PASS == 0

// Outside the resident terrain counts as air, as that is how the scene draws it
bool IsSolid(int3 in_block)
{
	const uint entry = IsResident(in_block) ? terrainBlocks[TerrainTexel(in_block)] : 0u;

	return (entry & gpuBlockPatternMask) != 0 && ((entry >> gpuBlockFadeShift) & gpuBlockFadeMask) != (uint)blockClear;
}

[numthreads(4, 4, 4)]
void main(uint3 in_id : SV_DispatchThreadID)
{
	if (any((int3)in_id >= terrainPass.dispatchSize.xyz))
	{
		return;
	}

	const int3 block = terrainPass.dispatchMin.xyz + (int3)in_id;
	uint distance = IsSolid(block) ? 0 : blockDistanceLimit;

	for (int k = 1; k < (int)distance; ++k)
	{
		if (IsSolid(block - int3(k, 0, 0)) || IsSolid(block + int3(k, 0, 0)))
		{
			distance = k;
		}
	}

	fieldOut[ScratchTexel(block)] = distance;
}

#else

#if DISTANCE_PASS == 1
static const int3 passAxis = int3(0, 1, 0);
#else
static const int3 passAxis = int3(0, 0, 1);
#endif

uint Field(int3 in_block)
{
	return IsResident(in_block) ? fieldIn[ScratchTexel(in_block)] : blockDistanceLimit;
}

[numthreads(4, 4, 4)]
void main(uint3 in_id : SV_DispatchThreadID)
{
	if (any((int3)in_id >= terrainPass.dispatchSize.xyz))
	{
		return;
	}

	const int3 block = terrainPass.dispatchMin.xyz + (int3)in_id;
	uint distance = Field(block);

	// Nothing k away can be nearer than k, so the search stops there
	for (int k = 1; k < (int)distance; ++k)
	{
		distance = min(distance, max((uint)k, Field(block - passAxis * k)));
		distance = min(distance, max((uint)k, Field(block + passAxis * k)));
	}

#if DISTANCE_PASS == 1
	fieldOut[ScratchTexel(block)] = distance;
#else
	const uint3 texel = TerrainTexel(block);
	const uint kept = ((1u << gpuBlockOpenShift) - 1u) | ((uint)gpuBlockFadeMask << gpuBlockFadeShift);

	uint open = 0;

	// Zero only for a solid block
	if (distance > 0)
	{
		for (int axis = 0; axis < 3; ++axis)
		{
			const int3 side = int3(axis == 0, axis == 1, axis == 2);

			open |= Field(block - side) > 0 && Field(block + side) > 0 ? 1u << axis : 0u;
		}
	}

	terrainBlocks[texel] = (terrainBlocks[texel] & kept) | (open << gpuBlockOpenShift) | (distance << gpuBlockDistanceShift);
#endif
}

#endif
