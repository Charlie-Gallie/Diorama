#pragma once

#include "solar/core/Math.hpp"
#include "world/RoomMap.hpp"

#include <cstdint>
#include <vector>

namespace solar::cutaway
{
	// What a column of a room has in it
	enum class Part : uint8_t
	{
		OUTSIDE,

		// Floor, and anything that can be walked on, stands by itself or is low
		INSIDE,

		// Something tall against a wall, which goes with it when the wall is in front
		AGAINST_WALL,

		// The way through a wall, which goes with it too
		DOORWAY,

		// The wall round it
		EDGE,
	};

	// A room by column: how high its floor and its ceiling are, looking past what stands on the one and hangs from the other,
	// and what is there
	struct RoomShape
	{
		std::vector<int> floors;
		std::vector<int> ceilings;
		std::vector<Part> parts;
	};

	RoomShape FindRoomShape(const world::RoomMap& in_rooms, const std::vector<world::RoomMap::ColumnBlocks>& in_columns);

	// Which sides of the room a column of it is on, as a bit for each of columnSides, so whoever draws it can tell whether it
	// is in front. None for one that is INSIDE
	uint32_t FindWallSides(const RoomShape& in_shape, int in_column);

	// What can be got to within some columns of the ways out of a room, along with the room, and how far away each column of
	// that is, or world::noValue
	std::vector<world::RoomMap::ColumnBlocks> FindAhead(const world::RoomMap& in_rooms, const std::vector<world::RoomMap::ColumnBlocks>& in_columns, int in_ahead, std::vector<int>& out_distances);
}
