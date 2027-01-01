#pragma once

// The terrain's units and the block entry format. Shared by the engine, the renderer and modules, so
// it holds only constants and plain functions

#include <cstdint>

namespace solar::world
{
inline constexpr int voxelsPerMetre = 40;

// A block is a quarter of a metre, so 10 voxels along each side at the world density
inline constexpr int blockVoxels = 10;

// A chunk is 8 m, so 32 blocks along each side
inline constexpr int chunkBlocks = 32;
inline constexpr int chunkBlockCount = chunkBlocks * chunkBlocks * chunkBlocks;

// Which kind of block, as a number handed out for this session. 0 is air. Saves carry names instead,
// and whoever joins a server is told which name each number stands for. A type of its own rather than
// a plain number, so that nothing can write one somewhere it would mean another block next time
struct BlockType
{
	uint16_t value = 0;

	bool operator==(const BlockType&) const = default;
};

inline constexpr BlockType airBlock = {};

// Which chunk, counted in whole chunks from the origin. 64-bit so nothing derived from it can
// overflow on the way to a voxel, long before the world's size would matter
struct ChunkCoord
{
	int64_t x = 0;
	int64_t y = 0;
	int64_t z = 0;

	bool operator==(const ChunkCoord&) const = default;
};

// Which block, counted in whole blocks from the origin.
struct BlockPosition
{
	int64_t x = 0;
	int64_t y = 0;
	int64_t z = 0;

	bool operator==(const BlockPosition&) const = default;
};

// One cell of terrain: the type in the low 16 bits, then 5 bits of orientation. The orientation
// is one of 24, but only the four quarter turns about the vertical (0 to 3) are drawn so far
struct BlockEntry
{
	uint32_t value = 0;

	bool operator==(const BlockEntry&) const = default;
};

// Every way a cube can be turned
inline constexpr uint32_t blockOrientationCount = 24;

inline constexpr BlockEntry MakeBlock(BlockType in_type, uint32_t in_orientation = 0)
{
	return { in_type.value | ((in_orientation & 31u) << 16) };
}

inline constexpr BlockType BlockTypeOf(BlockEntry in_entry)
{
	return { static_cast<uint16_t>(in_entry.value & 0xFFFFu) };
}

inline constexpr uint32_t BlockOrientationOf(BlockEntry in_entry)
{
	return (in_entry.value >> 16) & 31u;
}

// A block inside its chunk, as an index into the chunk's entries. X varies fastest, then Y, then
// Z, which is also how the GPU lays out a 3D texture
inline constexpr int ChunkBlockIndex(int in_x, int in_y, int in_z)
{
	return (in_z * chunkBlocks + in_y) * chunkBlocks + in_x;
}
}
