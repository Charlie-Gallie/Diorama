#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "solar/core/Math.hpp"
#include "solar/world/Block.hpp"

namespace solar
{
// Where the blocks of one chunk have aged. It comes from the place in the world and nothing else, in patches from one
// block to a few meters across, so every block that meets at a corner gets the same answer for it.
class ChunkAge
{
public:
	explicit ChunkAge(const IVec3& in_chunk) :
		chunk(in_chunk)
	{
	}

	// Which corners of a block have aged if in_share of the world has, from 0 to 1. A bit for each, as AgedPattern
	// takes them, and as they are before the block is turned in_turns quarter turns.
	int GetCorners(const IVec3& in_block, uint32_t in_turns, float in_share);

private:
	static constexpr int SIDE = world::chunkBlocks + 1;

	// The share of the world that ages before this corner does, in steps from 1 to 255.
	uint8_t GetResistance(const IVec3& in_corner);

	IVec3 chunk;

	// Worked out when first asked for, as most chunks have few blocks that age. 0 until then.
	std::array<uint8_t, size_t{ SIDE } * SIDE * SIDE> resistances{};
};
}
