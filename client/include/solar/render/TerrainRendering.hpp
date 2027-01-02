#pragma once

#include "solar/core/Math.hpp"
#include "solar/world/Block.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace solar::voxel
{
struct Palette;
struct VoxelGrid;
}

namespace solar
{
// One block's voxel content, a grid of world::blockVoxels along each side. Every block of a type
// shares its patterns, which is why terrain costs a few bytes a block rather than a few kilobytes
// Patterns come in groups that share a palette, and a look starts at the start of one
struct BlockPattern
{
	static constexpr int groupSize = 8;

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

	// How much of it has aged, from 0 to 1. If any has then its patterns are as AgedPattern says, for each way that
	// the corners of a block can be, and where it has aged comes from its place in the world
	float aged = 0.0f;

	// Blocks with the same number here age as one. Where they meet, as little has aged as in the one that has the
	// least, so a worn one fades out towards a new one instead of ending at its edge.
	int agingSort = 0;

	bool operator==(const BlockLook&) const = default;
};

// A block that has aged nowhere or all over is seen the most, so there are this many of each
inline constexpr int agedEndPatterns = 8;
inline constexpr int agedPatternCount = 2 * agedEndPatterns + 254;

// Which of a look's patterns has aged at these corners, a bit for each with x as the lowest and z as the highest.
// in_hash picks between those that are alike
constexpr int AgedPattern(int in_corners, uint32_t in_hash)
{
	constexpr int allCorners = 255;

	if (in_corners == 0 || in_corners == allCorners)
	{
		return static_cast<int>(in_hash % agedEndPatterns) + (in_corners == 0 ? 0 : agedEndPatterns);
	}

	return 2 * agedEndPatterns + in_corners - 1;
}

// One chunk's blocks for the renderer to copy, world::chunkBlockCount of them laid out as
// world::ChunkBlockIndex says
struct TerrainChunk
{
	IVec3 coord = { 0, 0, 0 };
	const world::BlockEntry* blocks = nullptr;

	// The blocks of the chunks around it and of itself, as ChunkAround numbers them. Null for one that is not here.
	std::array<const world::BlockEntry*, 27> around = {};
};

// in_offset is from -1 to 1 along each axis.
constexpr size_t ChunkAround(const IVec3& in_offset)
{
	return static_cast<size_t>((in_offset.z + 1) * 9 + (in_offset.y + 1) * 3 + in_offset.x + 1);
}
}
