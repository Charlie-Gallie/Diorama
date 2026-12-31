#pragma once

#include "world/RoomMap.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <limits>
#include <vector>

// Works on the columns of a RoomMap, either on the blocks of one as the bits of a number, lowest first, or on one number for
// each of them all, such as how high the floor is there
namespace solar::world
{
	// The four columns that share a side with one, in opposite pairs
	constexpr std::array<IVec2, 4> columnSides = { { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } } };

	inline IVec2 PlaceOf(int in_column)
	{
		return { in_column % RoomMap::width, in_column / RoomMap::width };
	}

	inline bool IsInMap(const IVec2& in_place)
	{
		return in_place.x >= 0 && in_place.y >= 0 && in_place.x < RoomMap::width && in_place.y < RoomMap::width;
	}

	// The column some way along from another, or negative past the side of the map
	inline int ColumnBeside(int in_column, const IVec2& in_along)
	{
		const IVec2 place = PlaceOf(in_column) + in_along;
		return IsInMap(place) ? RoomMap::ColumnIndex(place.x, place.y) : -1;
	}

	inline bool HasBlock(uint64_t in_bits, int in_y)
	{
		return in_y >= 0 && in_y < RoomMap::height && ((in_bits >> in_y) & 1) != 0;
	}

	// The bits from one up to but not including another
	inline uint64_t BitsFrom(int in_low, int in_high)
	{
		const int low = std::max(in_low, 0);
		const int high = std::min(in_high, RoomMap::height);

		return low < high ? (~uint64_t{ 0 } << low) & (~uint64_t{ 0 } >> (RoomMap::height - high)) : 0;
	}

	// Every bit of in_solid that is joined to one in in_from
	inline uint64_t FillRuns(uint64_t in_from, uint64_t in_solid)
	{
		uint64_t up = in_from & in_solid;
		uint64_t down = up;
		uint64_t throughUp = in_solid;
		uint64_t throughDown = in_solid;

		for (int step = 1; step < RoomMap::height; step *= 2)
		{
			up |= throughUp & (up << step);
			throughUp &= throughUp << step;
			down |= throughDown & (down >> step);
			throughDown &= throughDown >> step;
		}

		return up | down;
	}

	// How tall the player is, in blocks
	constexpr int standingHeight = 8;

	// The lowest block of everywhere in_air has room for the player to stand
	inline uint64_t FindHeadroom(uint64_t in_air)
	{
		static_assert(standingHeight == 8);

		uint64_t runs = in_air & (in_air >> 1);
		runs &= runs >> 2;

		return runs & (runs >> 4);
	}

	// The blocks of a room in a column that something can be stood on, as the bits of the ones just above that
	inline uint64_t FindFloors(uint64_t in_blocks, uint64_t in_solid)
	{
		return in_blocks & FindHeadroom(~in_solid) & (in_solid << 1 | 1);
	}

	// The heights of the first and the last block in a column with a bit for each
	inline int LowestBit(uint64_t in_bits)
	{
		return std::countr_zero(in_bits);
	}

	inline int HighestBit(uint64_t in_bits)
	{
		return 63 - std::countl_zero(in_bits);
	}

	// Stands for a column that has none
	constexpr int noValue = std::numeric_limits<int>::min();

	// The lowest or the highest value within reach of every column. Only those that have one get another, unless they
	// are to spread to those beside them
	template <typename Pick>
	void SpreadValues(std::vector<int>& inout_values, int in_reach, bool in_isWider, Pick&& in_pick)
	{
		const auto take = [&](int in_a, int in_b)
		{
			return in_a == noValue ? in_b : (in_b == noValue ? in_a : in_pick(in_a, in_b));
		};

		std::vector<int> across(RoomMap::columnCount, noValue);

		for (int column = 0; column < RoomMap::columnCount; ++column)
		{
			const int x = column % RoomMap::width;

			for (int beside = std::max(x - in_reach, 0); beside <= std::min(x + in_reach, RoomMap::width - 1); ++beside)
			{
				across[static_cast<size_t>(column)] = take(across[static_cast<size_t>(column)], inout_values[static_cast<size_t>(column - x + beside)]);
			}
		}

		for (int column = 0; column < RoomMap::columnCount; ++column)
		{
			if (inout_values[static_cast<size_t>(column)] == noValue && in_isWider == false)
			{
				continue;
			}

			const int z = column / RoomMap::width;
			int value = noValue;

			for (int beside = std::max(z - in_reach, 0); beside <= std::min(z + in_reach, RoomMap::width - 1); ++beside)
			{
				value = take(value, across[static_cast<size_t>(beside * RoomMap::width + column % RoomMap::width)]);
			}

			inout_values[static_cast<size_t>(column)] = value;
		}
	}

	inline void SpreadLowest(std::vector<int>& inout_values, int in_reach, bool in_isWider = false)
	{
		SpreadValues(inout_values, in_reach, in_isWider, [](int in_a, int in_b)
		{
			return std::min(in_a, in_b);
		});
	}

	inline void SpreadHighest(std::vector<int>& inout_values, int in_reach, bool in_isWider = false)
	{
		SpreadValues(inout_values, in_reach, in_isWider, [](int in_a, int in_b)
		{
			return std::max(in_a, in_b);
		});
	}
}
