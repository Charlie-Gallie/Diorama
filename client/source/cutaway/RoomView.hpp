#pragma once

#include "cutaway/Buildings.hpp"
#include "cutaway/RoomShape.hpp"
#include "solar/render/CutawayView.hpp"

#include <vector>

namespace solar::cutaway
{
	// Where the player is, as far as drawing it goes
	struct RoomPlace
	{
		// What they see of the room they are in, which is empty in the open
		std::vector<world::RoomMap::ColumnBlocks> columns;

		// The same with whatever of it is not shown as it goes up into the storey over it, which is where the way out is
		std::vector<world::RoomMap::ColumnBlocks> whole;

		// What else is as light as that, such as the stairs down from it
		std::vector<world::RoomMap::ColumnBlocks> below;

		// The covered space that is all round it, such as the cave a house stands in, or 0 if that is open to the sky
		int around = 0;

		// The building it is in and the storey of that, or null
		const Building* building = nullptr;
		const Storey* storey = nullptr;

		// Under the ground, so nothing round it is drawn, or down in it but open at the top
		bool isAlone = false;
		bool isSunken = false;

		// How tall what is left of a near wall is, and how far past the ways out of the room is shown, in blocks
		int edge = 1;
		int ahead = 0;
	};

	// The covered space that is over the most of a room, or 0 if it is open to the sky
	int FindSpaceOver(const world::RoomMap& in_rooms, int in_room);

	// How the room is drawn and how light everything is
	CutawayMap MakeRoomMap(const world::RoomMap& in_rooms, const RoomShape& in_shape, const RoomPlace& in_place);

	// Whether anything standing in a world block is drawn. It is not in the dark, nor outside a room that nothing is drawn around
	bool IsInDrawnSpace(const CutawayMap& in_map, const glm::i64vec3& in_block);
}
