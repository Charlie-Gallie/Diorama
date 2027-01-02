#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/world/Block.hpp"

#include <cstdint>

namespace solar::world
{
// A box of whole chunks
struct ChunkBox
{
	ChunkCoord min;
	ChunkCoord size;

	bool Contains(const ChunkCoord& in_chunk) const
	{
		return in_chunk.x >= min.x && in_chunk.x < min.x + size.x &&
			in_chunk.y >= min.y && in_chunk.y < min.y + size.y &&
			in_chunk.z >= min.z && in_chunk.z < min.z + size.z;
	}

	int64_t GetCount() const
	{
		return size.x * size.y * size.z;
	}

	bool operator==(const ChunkBox&) const = default;
};

// Calls in_function(coord) for every chunk in the box
template <typename Function>
void ForEachIn(const ChunkBox& in_box, Function&& in_function)
{
	for (int64_t z = in_box.min.z; z < in_box.min.z + in_box.size.z; ++z)
	{
		for (int64_t y = in_box.min.y; y < in_box.min.y + in_box.size.y; ++y)
		{
			for (int64_t x = in_box.min.x; x < in_box.min.x + in_box.size.x; ++x)
			{
				in_function(ChunkCoord{ x, y, z });
			}
		}
	}
}

inline constexpr double chunkMetres = static_cast<double>(chunkBlocks * blockVoxels) / voxelsPerMetre;

// How far past the middle chunk of a box the point it follows may go before the box does, in chunks. Without
// it, standing on a chunk's edge would move the box back and forth every step
inline constexpr double boxHysteresis = 0.5;

// The chunk a point in metres is in
ChunkCoord ChunkOf(const DVec3& in_position);

// How far under the point it follows a box of this many chunks is sure to reach, in meters.
double GetLeastDepth(int64_t in_height);

// The box of this size to have around a point, which is in_box itself unless the point has strayed too far from
// where it belongs in it
ChunkBox FollowWithBox(const ChunkBox& in_box, const ChunkCoord& in_size, const DVec3& in_focus);
}
