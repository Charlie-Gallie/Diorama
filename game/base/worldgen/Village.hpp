#pragma once

#include "solar/world/Block.hpp"

#include <cstdint>
#include <span>

// A few houses and shops around the streets where the player starts. Where they stand is fixed for now, and
// everything else about each one is worked out from the seed: its size, storeys, materials, roof, doors,
// windows and what is inside
namespace village
{
	// Metres from the origin that have to be level, so a building never stands on a slope
	inline constexpr float flatRadius = 26.0f;

	// Looks up the block types, once the module has started
	void Initialize();

	// Writes whatever part of the village falls in a chunk over the terrain already in it. Decided block by
	// block from the seed alone, so chunks can be asked for in any order
	void Place(const solar::world::ChunkCoord& in_chunk, uint64_t in_seed, std::span<solar::world::BlockEntry> inout_blocks);
}
