#include "world/ChunkBox.hpp"

#include <cmath>

namespace solar::world
{
	namespace
	{
		// How much of the box there always is under and over the focus, in chunks. There is far less of it that way, so it is
		// not kept in the middle but where all of a tall house is there with someone on its ground floor or in its cellar
		constexpr double leastBelow = 1.0;
		constexpr double leastAbove = 1.5;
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

		// Where the focus belongs in the box, and how far from there it may be before the box follows
		const double places[3] = {
			static_cast<double>(in_size.x / 2) + 0.5,
			(leastBelow + static_cast<double>(in_size.y) - leastAbove) / 2.0,
			static_cast<double>(in_size.z / 2) + 0.5,
		};
		const double slack[3] = { 0.5 + boxHysteresis, (static_cast<double>(in_size.y) - leastAbove - leastBelow) / 2.0, 0.5 + boxHysteresis };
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
