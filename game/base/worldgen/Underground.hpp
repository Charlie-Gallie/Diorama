#pragma once

#include "solar/world/Block.hpp"

#include <cstdint>
#include <span>

// A cellar under the village and the caves beyond it, reached by a stair a short walk from where the player
// starts. The cellar has a store room, one passage leads down from it to a large cavern, and another climbs
// back up from there. Everything is fixed in place for now apart from the roughness of the caves
namespace underground
{
	// Looks up the block types, once the module has started
	void Initialize();

	// Digs whatever part of it falls in a chunk out of the terrain already there, from the seed alone, so
	// chunks can be asked for in any order
	void Place(const solar::world::ChunkCoord& in_chunk, uint64_t in_seed, std::span<solar::world::BlockEntry> inout_blocks);
}
