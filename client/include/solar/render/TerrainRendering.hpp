#pragma once

#include "solar/core/Math.hpp"
#include "solar/world/Block.hpp"

namespace solar::voxel
{
struct Palette;
struct VoxelGrid;
}

namespace solar
{
// One block's voxel content, a grid of world::blockVoxels along each side. Every block of a type
// shares its patterns, which is why terrain costs a few bytes a block rather than a few kilobytes
struct BlockPattern
{
	const voxel::VoxelGrid* grid = nullptr;
	const voxel::Palette* palette = nullptr;
};

// Which patterns a block type is drawn with. A block picks one of its variants from a hash of its
// position, so a field of one type does not repeat. Indexed by world::BlockType, so entry 0 is air
// and is never drawn
struct BlockLook
{
	int firstPattern = 0;
	int variantCount = 0;

	// Whether it is turned by that same hash rather than the way it was placed
	bool hasRandomTurn = false;

	bool operator==(const BlockLook&) const = default;
};

// One chunk's blocks for the renderer to copy, world::chunkBlockCount of them laid out as
// world::ChunkBlockIndex says
struct TerrainChunk
{
	IVec3 coord = { 0, 0, 0 };
	const world::BlockEntry* blocks = nullptr;
};
}
