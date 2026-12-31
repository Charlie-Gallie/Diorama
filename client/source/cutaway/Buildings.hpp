#pragma once

#include "solar/core/Math.hpp"
#include "world/RoomMap.hpp"

#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace solar::cutaway
{
	// One storey of a building, and what is left of it when it is cut open with everything above it gone. Nothing below its
	// floor is ever part of it, whatever is down there.
	//
	// The walls are taken apart into straight stretches, from one corner or junction to the next, and each of those can be
	// lowered by itself. Nothing else on the storey moves when one does, other than what hangs on it
	struct Storey
	{
		// Something with this height cut off is whole
		static constexpr uint8_t uncut = std::numeric_limits<uint8_t>::max();

		struct Column
		{
			// Where it is cut when the storey is open, in blocks from the bottom of the map, or uncut
			uint8_t open = uncut;

			// The stretches of wall it is part of, as an index into groups, or 0 for none of them
			uint16_t group = 0;

			// The room it is in, or 0 for a wall or outside
			uint16_t room = 0;

			// Outside the walls, if maybe under something that sticks out of them
			bool isOutside = false;
		};

		// The level most of the floor is at, and the one the storey is cut open at
		int floor = 0;
		int lid = 0;

		// A room with stairs in it is on every storey those go to
		std::vector<int> rooms;

		// By column of the box the building is in, x fastest
		std::vector<Column> columns;

		// How long each stretch of wall is, in blocks, and which of them go together, as in a corner
		std::vector<int> wallLengths;
		std::vector<std::vector<uint16_t>> groups;

		// Something that would be left in the air without what it hangs on, such as a lantern, a shutter or the roof over a
		// door with its posts
		struct Hanging
		{
			// By place in the box the building is in, and the blocks of it there
			std::vector<std::pair<int, uint64_t>> blocks;

			// Goes once all of these are down. Without any it goes with the ceiling
			std::vector<uint16_t> walls;
		};

		std::vector<Hanging> hangings;
	};

	// A way out of a building
	struct Door
	{
		// The middle of it at floor level, in blocks, and which way is out
		glm::dvec3 middle = { 0.0, 0.0, 0.0 };
		IVec2 out = { 0, 0 };
	};

	struct Building
	{
		// The box it is in seen from above, with room for what sticks out of it, up to but not including the high corner
		IVec2 low = { 0, 0 };
		IVec2 high = { 0, 0 };

		// One past its highest block. Whatever it has over the top of the map goes with what is just under that
		int top = 0;

		// The covered space that it stands in, such as a cave, or 0 in the open
		int around = 0;

		// From the lowest up
		std::vector<Storey> storeys;
		std::vector<Door> doors;

		int ColumnIndex(int in_x, int in_z) const { return (in_z - low.y) * (high.x - low.x) + in_x - low.x; }
	};

	// Every building that is all inside the map. One is anything with a room in it that would come away from the ground if
	// it was cut off at the ceiling of that
	std::vector<Building> FindBuildings(const world::RoomMap& in_rooms);
}
