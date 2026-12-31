#pragma once

#include "world/RoomMap.hpp"

#include <cstdint>
#include <vector>

namespace solar::cutaway
{
	// What says how light everywhere is while the player is where they are
	struct LightPlace
	{
		// The room they are in, which is as light as anything gets. Empty in the open
		std::vector<world::RoomMap::ColumnBlocks> room;

		// The rooms that count as the open, and how light those are
		std::vector<int> open;
		float openLight = 1.0f;

		// Tops of walls that have been cut down, which are lit as the open is
		std::vector<world::RoomMap::ColumnBlocks> cutWalls;

		// How far each column is past the ways out of a room in the ground and how far of that is shown, or empty when what is out
		// there does not go by that
		std::vector<int> distances;
		int ahead = 0;
	};

	// How light every block of the map is, going up a column first, as SceneShared.hlsli says.
	//
	// Any other room is dark, so what is in it is not given away by a wall that is out of the way or an open door. Only a
	// little light gets in through the ways into it, which is what shows that they are there
	std::vector<uint8_t> MakeRoomLight(const world::RoomMap& in_rooms, const LightPlace& in_place);
}
