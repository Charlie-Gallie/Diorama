#pragma once

#include <cstdint>
#include <span>

#include "solar/world/Block.hpp"

// An old garage with its yard, which the player starts just outside. It has a workshop with two bays, an office, a
// store and a shelter on its side. Where everything stands is fixed, and how it is painted and where it has fallen
// into disrepair comes from the seed. The cars and the tools are entities, which the scenery module puts there.
namespace garage
{
// Looks up the block types, once the module has started.
void Initialize();

// Writes whatever part of it falls in a chunk over the terrain already in it.
// Chunks can be asked for in any order.
void Place(
	const solar::world::ChunkCoord& in_chunk,
	uint64_t in_seed,
	std::span<solar::world::BlockEntry> inout_blocks
);
}
