#pragma once

#include "solar/core/Math.hpp"

#include <array>
#include <cstdint>
#include <vector>

namespace solar
{
	// How the room the player is in is shown: what rays from the camera are cut by if it is down in the ground, and how
	// light everything is. SceneShared.hlsli says what a column and a light hold and Cutaway.hlsli what is made of the first
	struct CutawayMap
	{
		static constexpr int layerCount = 3;
		static constexpr int width = 256;
		static constexpr int height = 64;

		// Which layers it has, as bits. Rays are not cut by anything with none
		int layers = 0;

		// The lowest corner, in world blocks
		glm::i64vec3 minBlock = { 0, 0, 0 };

		// The box of each layer that has anything in it, from the corner
		std::array<IVec3, layerCount> lows{};
		std::array<IVec3, layerCount> highs{};

		// How tall what is left of a near wall is, in blocks
		int edge = 1;

		// How much sun there is in the room, how near something has to be to cast a shadow there, in metres, and how light
		// everything outside the map is
		float sun = 1.0f;
		float shadowReach = 1000.0f;
		float outside = 1.0f;

		// Every layer's columns, one layer after another
		std::vector<uint32_t> columns;

		// By block, going up a column first and then along x. Empty when everything is as light as it is
		std::vector<uint8_t> lights;

		// Goes up whenever any of this changes
		uint64_t revision = 0;
	};

	// How far each block of the buildings around the player has faded away. A block that has gone is really gone: it is not
	// drawn, it casts no shadow and the light comes in where it was
	struct BlockFades
	{
		// Blocks along x and z, and blocks up. Whatever is over the top of a column goes with its highest block
		static constexpr int width = 256;
		static constexpr int height = 64;
		static constexpr int columnCount = width * width;

		// What a block can be, with everything between the first two part of the way there
		static constexpr uint8_t whole = 0;
		static constexpr uint8_t gone = 14;

		// Gone for as long as the building is open, so rays can be sent straight through. That takes a while to work out, so
		// nothing that may be back at the next turn of the camera is this
		static constexpr uint8_t clear = 15;

		// The lowest corner, in world blocks
		glm::i64vec3 minBlock = { 0, 0, 0 };

		// By block, going up a column first and then along x
		std::vector<uint8_t> values;

		// The box of columns that anything has faded in, from the corner and up to but not including the high one. Everything
		// outside it is whole, so nobody has to look there
		IVec2 low = { 0, 0 };
		IVec2 high = { 0, 0 };

		// Goes up whenever any of this changes
		uint64_t revision = 0;

		bool IsWhole() const { return low.x >= high.x || low.y >= high.y; }

		// Where the blocks of a column start
		static constexpr size_t RowOf(int in_x, int in_z) { return (static_cast<size_t>(in_z) * width + static_cast<size_t>(in_x)) * height; }
	};

	// The change from one map to another is spread over the screen a pixel at a time, so both are kept until it is done
	struct CutawayView
	{
		// Null when nothing is cut away and nothing was
		std::array<const CutawayMap*, 2> maps{};

		// Which of the two is shown now, and how much of the screen shows it, from 0 to 1
		int current = 0;
		float progress = 1.0f;

		// Null when every building is whole
		const BlockFades* fades = nullptr;

		// How strong the line round the room the player is in is, from 0 to 1
		float outline = 0.0f;
	};
}
