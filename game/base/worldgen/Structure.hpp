#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "solar/world/Block.hpp"

// A place in blocks. Anything built is close enough to the origin for ordinary integers.
struct Spot
{
	int x = 0;
	int y = 0;
	int z = 0;
};

// Something built out of blocks before any chunk asks for it, so that it can be made in layers: a wall first, and
// then a window over part of it. What is never touched leaves the terrain as it is.
class Structure
{
public:
	// Everything from in_low up to but not including in_high can be built in. The rest is left out.
	Structure(const Spot& in_low, const Spot& in_high);

	void Put(const Spot& in_spot, solar::world::BlockEntry in_block);

	// Both corners are included.
	void Fill(const Spot& in_low, const Spot& in_high, solar::world::BlockEntry in_block);

	// Whether anything was put there, which may have been air.
	bool IsTouched(const Spot& in_spot) const;

	// Writes whatever part of it falls in a chunk over what is already there.
	void CopyTo(const solar::world::ChunkCoord& in_chunk, std::span<solar::world::BlockEntry> inout_blocks) const;

private:
	bool Holds(const Spot& in_spot) const;
	size_t IndexOf(const Spot& in_spot) const;

	Spot low;
	Spot high;
	std::vector<solar::world::BlockEntry> blocks;
};
