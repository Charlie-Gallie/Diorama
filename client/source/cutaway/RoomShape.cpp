#include "cutaway/RoomShape.hpp"

#include "world/ColumnValues.hpp"

#include <algorithm>
#include <array>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int height = RoomMap::height;
		constexpr int columnCount = RoomMap::columnCount;

		// Looks past a table or a flight of stairs to the floor it stands on, and past a beam to the ceiling, in blocks
		// each way
		constexpr int floorReach = 6;
		constexpr int ceilingReach = 4;

		// A dip in the floor up to twice as wide as this is not part of it
		constexpr int dipReach = 4;

		// A dip in the floor deeper than this is a stairwell rather than part of the floor
		constexpr int deepestDip = 4;

		// How far down from the ceiling something can hang and still go with it, in blocks, and how far around such things
		// the ceiling is taken to be as low as they are
		constexpr int deepestLump = 3;
		constexpr int lumpReach = 4;

		// Seen from above, in columns, the most that a pillar covers
		constexpr size_t largestPillar = 25;

		// Something in a room taller than this hides what is behind it, in blocks
		constexpr int furnitureHeight = 4;

		// How far out from a wall something tall can come and still go with it, in blocks
		constexpr int deepestCupboard = 4;

		// How far round the room its walls go, in blocks
		constexpr int edgeReach = 2;

		// The widest and the longest way through a wall that goes with the wall, in columns
		constexpr int widestDoorway = 12;
		constexpr int longestDoorway = 3;

		// Something with the room on both sides of it and no wider than this stands in the room rather than at the side of it
		constexpr int widestPartition = 16;

		// One bit and those either side of it
		uint64_t BitsAround(int in_middle)
		{
			return BitsFrom(in_middle - 1, in_middle + 2);
		}

		// Where nearly all of a ceiling is level, brings down the little of it that is higher. That is mostly a stairwell,
		// and the floor it goes up through would be left hanging round it
		void LevelCeiling(std::vector<int>& inout_ceilings, const std::vector<uint8_t>& in_isIn)
		{
			std::array<size_t, height + 1> counts{};
			size_t total = 0;

			for (int column = 0; column < columnCount; ++column)
			{
				if (in_isIn[static_cast<size_t>(column)] != 0)
				{
					++counts[static_cast<size_t>(inout_ceilings[static_cast<size_t>(column)])];
					++total;
				}
			}

			const auto most = std::max_element(counts.begin(), counts.end());
			const int level = static_cast<int>(most - counts.begin());

			if (*most * 3 < total * 2)
			{
				return;
			}

			for (int& ceiling : inout_ceilings)
			{
				ceiling = std::min(ceiling, level);
			}
		}

		// What the column some way along from another is, or OUTSIDE past the side of the map
		Part PartAt(const std::vector<Part>& in_parts, int in_column, const IVec2& in_along)
		{
			const int column = ColumnBeside(in_column, in_along);
			return column >= 0 ? in_parts[static_cast<size_t>(column)] : Part::OUTSIDE;
		}

		// Which walls something tall stands against. Looks past the rest of it, but not far, or the whole length of a row
		// of shelves would go with whatever is at the end of it
		uint32_t FindWallsBehind(const std::vector<Part>& in_parts, int in_column)
		{
			uint32_t found = 0;

			for (size_t side = 0; side < columnSides.size(); ++side)
			{
				int step = 1;

				while (step < deepestCupboard && PartAt(in_parts, in_column, columnSides[side] * step) == Part::AGAINST_WALL)
				{
					++step;
				}

				const Part behind = PartAt(in_parts, in_column, columnSides[side] * step);
				found |= behind == Part::EDGE || behind == Part::OUTSIDE ? 1u << side : 0u;
			}

			// Something that fills the space between two walls is not against either
			for (const uint32_t pair : { 3u, 12u })
			{
				found = (found & pair) == pair ? found & ~pair : found;
			}

			return found;
		}

		// Which sides of the room a wall or the way through one is on
		uint32_t FindSidesOfWall(const std::vector<Part>& in_parts, int in_column)
		{
			const bool isEdge = in_parts[static_cast<size_t>(in_column)] == Part::EDGE;
			const auto isRoom = [&](Part in_part)
			{
				return in_part == Part::INSIDE || (isEdge && (in_part == Part::AGAINST_WALL || in_part == Part::DOORWAY));
			};

			// How many columns away the room is, or 0 for out of reach
			const auto findRoom = [&](const IVec2& in_side)
			{
				for (int step = 1; step <= widestPartition; ++step)
				{
					if (isRoom(PartAt(in_parts, in_column, in_side * step)))
					{
						return step;
					}
				}

				return 0;
			};

			std::array<int, columnSides.size()> distances{};
			uint32_t found = 0;
			bool isBeside = false;

			for (size_t side = 0; side < columnSides.size(); ++side)
			{
				distances[side] = findRoom(columnSides[side]);
				isBeside = isBeside || (distances[side] > 0 && (isEdge == false || distances[side] <= edgeReach));
			}

			for (size_t side = 0; side < columnSides.size(); ++side)
			{
				// The one across from it, as they come in pairs
				const int across = distances[side ^ 1];

				if (distances[side] == 0 && across > 0 && (isEdge == false || across <= edgeReach))
				{
					found |= 1u << side;
				}
			}

			if (isBeside)
			{
				return found;
			}

			// The corner between two walls belongs to both
			for (int z = -edgeReach; z <= edgeReach; ++z)
			{
				for (int x = -edgeReach; x <= edgeReach; ++x)
				{
					if (x != 0 && z != 0 && isRoom(PartAt(in_parts, in_column, { x, z })))
					{
						found |= (x > 0 ? 1u : 2u) | (z > 0 ? 4u : 8u);
					}
				}
			}

			return found;
		}
	}

	RoomShape FindRoomShape(const RoomMap& in_rooms, const std::vector<RoomMap::ColumnBlocks>& in_columns)
	{
		RoomShape shape;
		shape.floors.assign(columnCount, 0);
		shape.ceilings.assign(columnCount, 0);
		shape.parts.assign(columnCount, Part::OUTSIDE);

		std::vector<uint8_t> isIn(columnCount);
		std::vector<int> bottoms(columnCount, noValue);
		std::vector<int> tops(columnCount, noValue);

		for (const auto& [column, blocks] : in_columns)
		{
			isIn[static_cast<size_t>(column)] = 1;
			bottoms[static_cast<size_t>(column)] = LowestBit(blocks);
			tops[static_cast<size_t>(column)] = HighestBit(blocks) + 1;
		}

		std::vector<int> floors = bottoms;
		const std::vector<int> ownTops = tops;

		SpreadLowest(floors, floorReach);
		SpreadHighest(floors, floorReach + dipReach);
		SpreadLowest(floors, dipReach);

		// Out past the walls and back, so a roof that slopes down to one is not taken to be as high there as further in
		SpreadHighest(tops, ceilingReach, true);
		SpreadLowest(tops, ceilingReach);

		LevelCeiling(tops, isIn);

		for (int column = 0; column < columnCount; ++column)
		{
			if (isIn[static_cast<size_t>(column)] != 0)
			{
				shape.floors[static_cast<size_t>(column)] = floors[static_cast<size_t>(column)];
				shape.ceilings[static_cast<size_t>(column)] = tops[static_cast<size_t>(column)];
			}
		}

		std::vector<int> joined;

		// Joined columns that in_isPart allows, starting from one of them. The last is told of each column beside them
		const auto gather = [&](int in_start, std::vector<uint8_t>& inout_visited, const auto& in_isPart, const auto& in_beside)
		{
			joined.clear();
			joined.push_back(in_start);
			inout_visited[static_cast<size_t>(in_start)] = 1;

			for (size_t next = 0; next < joined.size(); ++next)
			{
				const int column = joined[next];

				for (const IVec2& side : columnSides)
				{
					const int beside = ColumnBeside(column, side);

					if (beside < 0)
					{
						in_beside(-1);
						continue;
					}

					if (in_isPart(beside) == false)
					{
						in_beside(beside);
					}
					else if (inout_visited[static_cast<size_t>(beside)] == 0)
					{
						inout_visited[static_cast<size_t>(beside)] = 1;
						joined.push_back(beside);
					}
				}
			}
		};

		// Everywhere there is to stand, as the bits of the blocks just above whatever is stood on
		std::vector<uint64_t> standing(columnCount);
		std::vector<uint64_t> walked(columnCount);
		std::vector<int> waiting;

		for (const auto& [column, blocks] : in_columns)
		{
			const size_t index = static_cast<size_t>(column);
			const uint64_t solid = in_rooms.solid[index];

			standing[index] = FindFloors(blocks, solid);
			walked[index] = standing[index] & BitsAround(shape.floors[index]);

			if (walked[index] != 0)
			{
				waiting.push_back(column);
			}
		}

		// Then what can be walked to from the floor, up any steps
		while (waiting.empty() == false)
		{
			const int column = waiting.back();
			waiting.pop_back();

			const uint64_t from = walked[static_cast<size_t>(column)];

			for (const IVec2& side : columnSides)
			{
				const int beside = ColumnBeside(column, side);

				if (beside < 0)
				{
					continue;
				}

				const uint64_t reached = standing[static_cast<size_t>(beside)] & (from | from << 1 | from >> 1) & ~walked[static_cast<size_t>(beside)];

				if (reached != 0)
				{
					walked[static_cast<size_t>(beside)] |= reached;
					waiting.push_back(beside);
				}
			}
		}

		std::vector<uint8_t> isTall(columnCount);

		for (int column = 0; column < columnCount; ++column)
		{
			const size_t index = static_cast<size_t>(column);

			if (isIn[index] == 0)
			{
				continue;
			}

			// Wherever it starts, as a picture on a wall and the brickwork over a hearth do some way up
			const uint64_t tall = in_rooms.solid[index] & BitsFrom(shape.floors[index] + furnitureHeight, shape.ceilings[index]);
			isTall[index] = walked[index] == 0 && tall != 0 ? 1 : 0;
			shape.parts[index] = Part::INSIDE;

			// A shallow dip is part of the floor, and a deep one is only seen into from above
			if (bottoms[index] < shape.floors[index] && shape.floors[index] - bottoms[index] <= deepestDip)
			{
				shape.floors[index] = bottoms[index];
			}
		}

		// A pillar up to the ceiling has no air in it at all, and goes with the room if that is all round it
		std::vector<uint8_t> visited(columnCount);

		for (int column = 0; column < columnCount; ++column)
		{
			if (isIn[static_cast<size_t>(column)] != 0 || visited[static_cast<size_t>(column)] != 0)
			{
				continue;
			}

			bool reachesEdge = false;
			int lowest = height;
			int highest = 0;

			gather(column, visited, [&](int in_to)
			{
				return isIn[static_cast<size_t>(in_to)] == 0;
			}, [&](int in_beside)
			{
				reachesEdge = reachesEdge || in_beside < 0;

				if (in_beside >= 0)
				{
					lowest = std::min(lowest, shape.floors[static_cast<size_t>(in_beside)]);
					highest = std::max(highest, shape.ceilings[static_cast<size_t>(in_beside)]);
				}
			});

			if (reachesEdge || joined.size() > largestPillar)
			{
				continue;
			}

			for (const int part : joined)
			{
				shape.parts[static_cast<size_t>(part)] = Part::INSIDE;
				floors[static_cast<size_t>(part)] = lowest;
				shape.floors[static_cast<size_t>(part)] = lowest;
				shape.ceilings[static_cast<size_t>(part)] = highest;
			}
		}

		// Anything tall that touches a wall belongs with it
		std::fill(visited.begin(), visited.end(), uint8_t{ 0 });

		for (int column = 0; column < columnCount; ++column)
		{
			if (isTall[static_cast<size_t>(column)] == 0 || visited[static_cast<size_t>(column)] != 0)
			{
				continue;
			}

			bool touchesWall = false;

			gather(column, visited, [&](int in_to)
			{
				return isTall[static_cast<size_t>(in_to)] != 0;
			}, [&](int in_beside)
			{
				touchesWall = touchesWall || in_beside < 0 || shape.parts[static_cast<size_t>(in_beside)] == Part::OUTSIDE;
			});

			for (const int part : joined)
			{
				shape.parts[static_cast<size_t>(part)] = touchesWall ? Part::AGAINST_WALL : Part::INSIDE;
			}
		}

		// The way through a wall goes with the wall, or what is over it would hang in the air without it
		const std::vector<Part> whole = shape.parts;

		for (int column = 0; column < columnCount; ++column)
		{
			if (whole[static_cast<size_t>(column)] == Part::OUTSIDE)
			{
				continue;
			}

			const auto leaves = [&](const IVec2& in_side, int in_reach)
			{
				for (int step = 1; step <= in_reach; ++step)
				{
					if (PartAt(whole, column, in_side * step) == Part::OUTSIDE)
					{
						return step;
					}
				}

				return 0;
			};

			// Into the open rather than into a wall, a little above the floor
			const auto isOpen = [&](const IVec2& in_along)
			{
				const int beside = ColumnBeside(column, in_along);
				return beside >= 0 && HasBlock(in_rooms.solid[static_cast<size_t>(beside)], bottoms[static_cast<size_t>(column)] + 1) == false;
			};

			for (int axis = 0; axis < 2; ++axis)
			{
				const IVec2 across = axis == 0 ? IVec2(1, 0) : IVec2(0, 1);
				const int before = leaves(-across, widestDoorway);
				const int after = leaves(across, widestDoorway);

				if (isIn[static_cast<size_t>(column)] == 0 || before == 0 || after == 0 || before + after - 1 > widestDoorway || isOpen(-across * before) || isOpen(across * after))
				{
					continue;
				}

				for (const IVec2& along : { IVec2(across.y, across.x), IVec2(-across.y, -across.x) })
				{
					const int out = leaves(along, longestDoorway);

					if (out > 0 && isOpen(along * out))
					{
						shape.parts[static_cast<size_t>(column)] = Part::DOORWAY;
					}
				}
			}
		}

		// A wall goes from the floor to the ceiling of whatever of the room it is beside, looking past any dip in the
		// floor so its low edge is level
		for (int step = 0; step < edgeReach; ++step)
		{
			const std::vector<Part> before = shape.parts;

			for (int column = 0; column < columnCount; ++column)
			{
				if (before[static_cast<size_t>(column)] != Part::OUTSIDE)
				{
					continue;
				}

				int lowest = height;
				int highest = 0;

				for (int z = -1; z <= 1; ++z)
				{
					for (int x = -1; x <= 1; ++x)
					{
						const int beside = ColumnBeside(column, { x, z });

						if (beside >= 0 && before[static_cast<size_t>(beside)] != Part::OUTSIDE)
						{
							lowest = std::min(lowest, floors[static_cast<size_t>(beside)]);
							highest = std::max(highest, shape.ceilings[static_cast<size_t>(beside)]);
						}
					}
				}

				if ((in_rooms.solid[static_cast<size_t>(column)] & BitsFrom(lowest, highest)) != 0)
				{
					shape.parts[static_cast<size_t>(column)] = Part::EDGE;
					floors[static_cast<size_t>(column)] = lowest;
					shape.floors[static_cast<size_t>(column)] = lowest;
					shape.ceilings[static_cast<size_t>(column)] = highest;
				}
			}
		}

		// Lumps in a rough ceiling and beams close under it go with the ceiling, or they would hang in the air. Only once
		// the walls are done, which go up to the ceiling itself
		std::vector<int> lumps(columnCount, noValue);

		for (int column = 0; column < columnCount; ++column)
		{
			const size_t index = static_cast<size_t>(column);
			const int top = ownTops[index];

			if (shape.parts[index] != Part::INSIDE || top == noValue || top > shape.ceilings[index] || shape.ceilings[index] - top > deepestLump)
			{
				continue;
			}

			const uint64_t gap = BitsFrom(top, shape.ceilings[index]);

			if ((in_rooms.solid[index] & gap) == gap)
			{
				lumps[index] = top;
			}
		}

		// The air around them goes as well, and around any step in the ceiling, or a ray coming in beside one would hit
		// its side
		SpreadLowest(lumps, lumpReach, true);

		for (int column = 0; column < columnCount; ++column)
		{
			const size_t index = static_cast<size_t>(column);

			if (shape.parts[index] == Part::INSIDE && ownTops[index] != noValue && lumps[index] != noValue)
			{
				shape.ceilings[index] = std::min(shape.ceilings[index], std::max({ lumps[index], shape.ceilings[index] - deepestLump, shape.floors[index] + 1 }));
			}
		}

		return shape;
	}

	uint32_t FindWallSides(const RoomShape& in_shape, int in_column)
	{
		switch (in_shape.parts[static_cast<size_t>(in_column)])
		{
		case Part::AGAINST_WALL:
			return FindWallsBehind(in_shape.parts, in_column);

		case Part::DOORWAY:
		case Part::EDGE:
			return FindSidesOfWall(in_shape.parts, in_column);

		default:
			return 0;
		}
	}

	std::vector<RoomMap::ColumnBlocks> FindAhead(const RoomMap& in_rooms, const std::vector<RoomMap::ColumnBlocks>& in_columns, int in_ahead, std::vector<int>& out_distances)
	{
		std::vector<uint64_t> reached(columnCount);
		out_distances.assign(columnCount, noValue);

		for (const auto& [column, blocks] : in_columns)
		{
			reached[static_cast<size_t>(column)] = blocks;
			out_distances[static_cast<size_t>(column)] = 0;
		}

		std::vector<uint64_t> next = reached;

		for (int step = 1; step <= in_ahead; ++step)
		{
			for (int column = 0; column < columnCount; ++column)
			{
				const uint64_t from = reached[static_cast<size_t>(column)];

				if (from == 0)
				{
					continue;
				}

				for (const IVec2& side : columnSides)
				{
					const int to = ColumnBeside(column, side);

					if (to < 0)
					{
						continue;
					}

					const size_t beside = static_cast<size_t>(to);
					const uint64_t air = ~in_rooms.solid[beside];
					const uint64_t into = from & air & ~next[beside];

					if (into == 0)
					{
						continue;
					}

					// All the way down, and up as well unless it comes out into the open, where there is no ceiling to stop at
					const int lowest = LowestBit(into);
					const uint16_t here = in_rooms.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(to, lowest))];
					uint64_t filled = FillRuns(into, air);

					if (in_rooms.rooms[static_cast<size_t>(here)].isOpen)
					{
						filled &= BitsFrom(0, HighestBit(into) + 1);
					}

					next[beside] |= filled;
					out_distances[beside] = out_distances[beside] == noValue ? step : out_distances[beside];
				}
			}

			reached = next;
		}

		std::vector<RoomMap::ColumnBlocks> columns;

		for (int column = 0; column < columnCount; ++column)
		{
			if (reached[static_cast<size_t>(column)] != 0)
			{
				columns.emplace_back(column, reached[static_cast<size_t>(column)]);
			}
		}

		return columns;
	}
}
