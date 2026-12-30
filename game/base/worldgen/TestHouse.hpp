#pragma once

#include "solar/world/Block.hpp"

#include <span>

// One building with every kind of space the camera has to cope with a few steps apart, for trying it out. A large
// room with pillars, two small rooms off it, a corridor with a stair, and below that a cellar, a store room, and a
// tunnel to a small cave
namespace testhouse
{
	// Looks up the block types, once the module has started
	void Initialize();

	// Writes whatever part of it falls in a chunk over what is already there, so chunks can be asked for in any order
	void Place(const solar::world::ChunkCoord& in_chunk, std::span<solar::world::BlockEntry> inout_blocks);
}
