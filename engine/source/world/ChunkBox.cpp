#include "world/ChunkBox.hpp"

#include <algorithm>
#include <cmath>

namespace solar::world
{
namespace
{
// How much of the box there always is under and over the focus, in chunks.
// The camera looks down, so all that can be spared is below, where the ground is for someone high up.
// What is above is enough for a tall house with someone on its ground floor.
constexpr double LEAST_BELOW = 1.0;
constexpr double LEAST_ABOVE = 1.5;

// How far the focus can go up and down before the box follows, in chunks, if it is high enough for that.
// Every row of chunks that comes into it is a lot to load.
constexpr double ROOM_TO_MOVE = 2.0;

double GetLeastBelow(int64_t in_height)
{
	return std::max(static_cast<double>(in_height) - LEAST_ABOVE - ROOM_TO_MOVE, LEAST_BELOW);
}
}

double GetLeastDepth(int64_t in_height)
{
	return GetLeastBelow(in_height) * chunkMetres;
}

ChunkCoord ChunkOf(const DVec3& in_position)
{
	return {
		static_cast<int64_t>(std::floor(in_position.x / chunkMetres)),
		static_cast<int64_t>(std::floor(in_position.y / chunkMetres)),
		static_cast<int64_t>(std::floor(in_position.z / chunkMetres)),
	};
}

ChunkBox FollowWithBox(const ChunkBox& in_box, const ChunkCoord& in_size, const DVec3& in_focus)
{
	const double inChunks[3] = { in_focus.x / chunkMetres, in_focus.y / chunkMetres, in_focus.z / chunkMetres };

	const double leastBelow = GetLeastBelow(in_size.y);

	// Where the focus belongs in the box, and how far from there it may be before the box follows
	const double places[3] = {
		static_cast<double>(in_size.x / 2) + 0.5,
		(leastBelow + static_cast<double>(in_size.y) - LEAST_ABOVE) / 2.0,
		static_cast<double>(in_size.z / 2) + 0.5,
	};
	const double slack[3] = {
		0.5 + boxHysteresis,
		(static_cast<double>(in_size.y) - LEAST_ABOVE - leastBelow) / 2.0,
		0.5 + boxHysteresis,
	};
	const int64_t min[3] = { in_box.min.x, in_box.min.y, in_box.min.z };

	bool isOutside = in_box.size != in_size;

	for (int axis = 0; axis < 3; ++axis)
	{
		isOutside = isOutside || std::abs(inChunks[axis] - static_cast<double>(min[axis]) - places[axis]) > slack[axis];
	}

	if (isOutside == false)
	{
		return in_box;
	}

	const auto lowest = [&](int in_axis)
	{
		return static_cast<int64_t>(std::floor(inChunks[in_axis] - places[in_axis] + 0.5));
	};

	return { .min = { lowest(0), lowest(1), lowest(2) }, .size = in_size };
}
}
