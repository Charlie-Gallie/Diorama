#include "Structure.hpp"

#include <algorithm>
#include <cstddef>

using namespace solar;

namespace
{
// No block has this number, as types are given out from the lowest.
constexpr world::BlockEntry UNTOUCHED = { 0xFFFFFFFFu };
}

Structure::Structure(const Spot& in_low, const Spot& in_high) :
	low(in_low),
	high(in_high),
	blocks(
		static_cast<size_t>(in_high.x - in_low.x) * static_cast<size_t>(in_high.y - in_low.y) *
			static_cast<size_t>(in_high.z - in_low.z),
		UNTOUCHED
	)
{
}

void Structure::Put(const Spot& in_spot, world::BlockEntry in_block)
{
	if (Holds(in_spot))
	{
		blocks[IndexOf(in_spot)] = in_block;
	}
}

void Structure::Fill(const Spot& in_low, const Spot& in_high, world::BlockEntry in_block)
{
	for (int z = in_low.z; z <= in_high.z; ++z)
	{
		for (int y = in_low.y; y <= in_high.y; ++y)
		{
			for (int x = in_low.x; x <= in_high.x; ++x)
			{
				Put({ x, y, z }, in_block);
			}
		}
	}
}

bool Structure::IsTouched(const Spot& in_spot) const
{
	return Holds(in_spot) && blocks[IndexOf(in_spot)] != UNTOUCHED;
}

void Structure::CopyTo(const world::ChunkCoord& in_chunk, std::span<world::BlockEntry> inout_blocks) const
{
	constexpr int64_t SIZE = world::chunkBlocks;

	// Compared before anything is narrowed, as a chunk can be anywhere.
	const int64_t minX = in_chunk.x * SIZE;
	const int64_t minY = in_chunk.y * SIZE;
	const int64_t minZ = in_chunk.z * SIZE;

	for (int64_t z = std::max<int64_t>(minZ, low.z); z < std::min<int64_t>(minZ + SIZE, high.z); ++z)
	{
		for (int64_t y = std::max<int64_t>(minY, low.y); y < std::min<int64_t>(minY + SIZE, high.y); ++y)
		{
			for (int64_t x = std::max<int64_t>(minX, low.x); x < std::min<int64_t>(minX + SIZE, high.x); ++x)
			{
				const Spot spot = { static_cast<int>(x), static_cast<int>(y), static_cast<int>(z) };
				const world::BlockEntry block = blocks[IndexOf(spot)];

				if (block != UNTOUCHED)
				{
					const int index = world::ChunkBlockIndex(
						static_cast<int>(x - minX), static_cast<int>(y - minY), static_cast<int>(z - minZ)
					);
					inout_blocks[static_cast<size_t>(index)] = block;
				}
			}
		}
	}
}

bool Structure::Holds(const Spot& in_spot) const
{
	return in_spot.x >= low.x && in_spot.x < high.x && in_spot.y >= low.y && in_spot.y < high.y &&
		in_spot.z >= low.z && in_spot.z < high.z;
}

size_t Structure::IndexOf(const Spot& in_spot) const
{
	const auto x = static_cast<size_t>(in_spot.x - low.x);
	const auto y = static_cast<size_t>(in_spot.y - low.y);
	const auto z = static_cast<size_t>(in_spot.z - low.z);
	const auto width = static_cast<size_t>(high.x - low.x);
	const auto height = static_cast<size_t>(high.y - low.y);

	return (z * height + y) * width + x;
}
