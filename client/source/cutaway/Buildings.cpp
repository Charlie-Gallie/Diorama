#include "cutaway/Buildings.hpp"

#include "world/ColumnValues.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <iterator>
#include <optional>
#include <utility>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr int columnCount = RoomMap::columnCount;

		// More blocks than any building that fits in the view has. Anything larger is taken for the ground
		constexpr int largestBuilding = 40000;

		// Nor does one cover more columns than this, where a thin layer of ground covers nearly all of them
		constexpr int widestBuilding = 4096;

		// How different the floors of two rooms on one storey can be, and how much lower than the largest room another can be
		// open at and still be the one that decides for all of them, in blocks
		constexpr int storeyStep = 3;
		constexpr int lidStep = 4;

		// A storey is cut open under the first thing over this much of the room, such as a beam or where the roof comes down.
		// Anything lower than this many blocks above the floor has to be over most of it, or too little of the walls would be
		// left
		constexpr float leastOver = 0.03f;
		constexpr int lowestLid = 10;

		// Anything that goes less far than this either way is a pillar rather than a wall, in blocks
		constexpr int shortestWall = 6;

		// How far out of a building something can stick, in blocks
		constexpr int furthestOut = 5;

		// The widest doorway or window that is part of the wall it is in, rather than something over a room, in blocks
		constexpr int widestDoorway = 9;

		// How far below the floor of the storey the ground outside can be, in blocks
		constexpr int deepestGround = 4;

		// How much there has to be to stand on at one height for that to be a storey of its own, in columns, and how far over the
		// next one down it has to be
		constexpr int smallestFloor = 40;
		constexpr int lowestStorey = 8;

		// Seen this far over its floor, a storey whose walls are mostly thicker than this is down in the ground
		constexpr int wallLevel = 4;
		constexpr int thickestWall = 4;

		// How far over the floor a way out is looked for, and how far apart two parts of the same one can be
		constexpr int doorLevel = 2;
		constexpr double doorReach = 2.5;

		// Solid blocks that are joined to each other above some height, by column
		struct Joined
		{
			std::vector<uint64_t> blocks;
			int from = 0;

			// The box they are in, up to but not including the high corner
			IVec3 low = { width, height, width };
			IVec3 high = { 0, 0, 0 };
		};

		// Nothing if they are part of the ground, or go past the side of the map
		std::optional<Joined> FindJoined(const RoomMap& in_rooms, const std::vector<RoomMap::ColumnBlocks>& in_seeds, int in_from)
		{
			Joined joined;
			joined.blocks.assign(columnCount, 0);
			joined.from = in_from;

			const uint64_t allowed = BitsFrom(in_from, height);

			std::vector<int> waiting;
			std::vector<uint8_t> isWaiting(columnCount);
			int count = 0;
			int covered = 0;

			const auto add = [&](int in_column, uint64_t in_blocks)
			{
				const uint64_t filled = FillRuns(in_blocks, in_rooms.solid[static_cast<size_t>(in_column)] & allowed);
				uint64_t& blocks = joined.blocks[static_cast<size_t>(in_column)];

				if ((filled & ~blocks) == 0)
				{
					return;
				}

				covered += blocks == 0 ? 1 : 0;
				count += std::popcount(filled & ~blocks);
				blocks |= filled;

				if (isWaiting[static_cast<size_t>(in_column)] == 0)
				{
					isWaiting[static_cast<size_t>(in_column)] = 1;
					waiting.push_back(in_column);
				}
			};

			for (const auto& [column, blocks] : in_seeds)
			{
				add(column, blocks);
			}

			while (waiting.empty() == false)
			{
				const int column = waiting.back();
				waiting.pop_back();
				isWaiting[static_cast<size_t>(column)] = 0;

				const IVec2 place = PlaceOf(column);

				if (count > largestBuilding || covered > widestBuilding || place.x == 0 || place.y == 0 || place.x == width - 1 || place.y == width - 1)
				{
					return std::nullopt;
				}

				const uint64_t blocks = joined.blocks[static_cast<size_t>(column)];
				const uint64_t touching = blocks | blocks << 1 | blocks >> 1;

				for (int z = -1; z <= 1; ++z)
				{
					for (int x = -1; x <= 1; ++x)
					{
						add(RoomMap::ColumnIndex(place.x + x, place.y + z), touching);
					}
				}
			}

			for (int column = 0; column < columnCount; ++column)
			{
				const uint64_t blocks = joined.blocks[static_cast<size_t>(column)];

				if (blocks != 0)
				{
					const IVec3 place(column % width, 0, column / width);
					joined.low = glm::min(joined.low, place + IVec3(0, LowestBit(blocks), 0));
					joined.high = glm::max(joined.high, place + IVec3(1, HighestBit(blocks) + 1, 1));
				}
			}

			return count > 0 ? std::optional(std::move(joined)) : std::nullopt;
		}

		// The highest of the lowest tenth
		int FindLowTenth(std::vector<int> in_levels)
		{
			const auto tenth = in_levels.begin() + static_cast<ptrdiff_t>(in_levels.size() / 10);
			std::nth_element(in_levels.begin(), tenth, in_levels.end());

			return *tenth;
		}

		// One level of a room of a building, which is all of it unless it has stairs or a gallery
		struct Inside
		{
			int room = 0;
			int floor = 0;

			// A little above the lowest of it
			int ceiling = 0;

			// What it has over that floor, up to its ceiling
			std::vector<RoomMap::ColumnBlocks> columns;
		};

		// The heights a room can be lived at. Something else that is stood on, such as a table, is not one, nor is a step
		std::vector<int> FindFloorLevels(const RoomMap& in_rooms, const RoomMap::Room& in_room)
		{
			std::array<int, height> counts{};

			for (const auto& [column, blocks] : in_room.columns)
			{
				for (uint64_t left = FindFloors(blocks, in_rooms.solid[static_cast<size_t>(column)]); left != 0; left &= left - 1)
				{
					++counts[static_cast<size_t>(LowestBit(left))];
				}
			}

			std::vector<int> levels;

			// The most of it first, and nothing close to one that is already there
			while (true)
			{
				const auto most = std::max_element(counts.begin(), counts.end());

				if (*most == 0 || (levels.empty() == false && *most < smallestFloor))
				{
					break;
				}

				const int level = static_cast<int>(most - counts.begin());
				levels.push_back(level);

				std::fill(counts.begin() + std::max(level - lowestStorey + 1, 0), counts.begin() + std::min(level + lowestStorey, height), 0);
			}

			std::sort(levels.begin(), levels.end());

			return levels;
		}

		// Whether what is round a level of a room is the ground rather than walls, as at the bottom of stairs down to a cellar
		bool IsInGround(const RoomMap& in_rooms, const Inside& in_inside)
		{
			const int level = in_inside.floor + wallLevel;

			int walls = 0;
			int ground = 0;

			for (const auto& [column, blocks] : in_inside.columns)
			{
				if (HasBlock(blocks, level) == false)
				{
					continue;
				}

				for (const IVec2& side : columnSides)
				{
					int thickness = 0;

					for (int beside = ColumnBeside(column, side); thickness <= thickestWall && beside >= 0 && HasBlock(in_rooms.solid[static_cast<size_t>(beside)], level); beside = ColumnBeside(beside, side))
					{
						++thickness;
					}

					walls += thickness > 0 ? 1 : 0;
					ground += thickness > thickestWall ? 1 : 0;
				}
			}

			return ground * 2 > walls;
		}

		// Every level of a room that is not down in the ground
		std::vector<Inside> FindLevels(const RoomMap& in_rooms, int in_room)
		{
			const RoomMap::Room& room = in_rooms.rooms[static_cast<size_t>(in_room)];
			std::vector<Inside> found;

			for (const int level : FindFloorLevels(in_rooms, room))
			{
				Inside inside;
				inside.room = in_room;
				inside.floor = level;

				std::vector<int> ceilings;

				for (const auto& [column, blocks] : room.columns)
				{
					const uint64_t here = FillRuns(blocks & BitsFrom(level, level + wallLevel), blocks) & BitsFrom(level, height);

					if (here != 0)
					{
						inside.columns.emplace_back(column, here);
						ceilings.push_back(HighestBit(here) + 1);
					}
				}

				if (ceilings.empty() == false && IsInGround(in_rooms, inside) == false)
				{
					inside.ceiling = FindLowTenth(std::move(ceilings));
					found.push_back(std::move(inside));
				}
			}

			return found;
		}

		// The columns that a storey of a building has to do with
		struct Area
		{
			IVec2 low;
			IVec2 high;

			int Width() const { return high.x - low.x; }
			int Count() const { return Width() * (high.y - low.y); }
			bool Has(const IVec2& in_place) const { return in_place.x >= 0 && in_place.y >= 0 && in_place.x < high.x - low.x && in_place.y < high.y - low.y; }
			IVec2 PlaceOf(int in_index) const { return { in_index % Width(), in_index / Width() }; }

			// The place some way along from another, or negative outside
			int Beside(int in_index, const IVec2& in_along) const
			{
				const IVec2 place = PlaceOf(in_index) + in_along;
				return Has(place) ? place.y * Width() + place.x : -1;
			}

			// How far some places go each way
			IVec2 FindExtent(const std::vector<int>& in_places) const
			{
				IVec2 lowest = PlaceOf(in_places.front());
				IVec2 highest = lowest;

				for (const int place : in_places)
				{
					lowest = glm::min(lowest, PlaceOf(place));
					highest = glm::max(highest, PlaceOf(place));
				}

				return highest - lowest + 1;
			}

			int ColumnOf(int in_index) const
			{
				const IVec2 place = PlaceOf(in_index) + low;
				return RoomMap::ColumnIndex(place.x, place.y);
			}
		};

		constexpr std::array<IVec2, 8> allSides = { { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } } };

		// Calls in_visit with every group of places next to each other, corners included
		template <typename IsIn, typename Visitor>
		void ForEachGroup(const Area& in_area, IsIn&& in_isIn, Visitor&& in_visit)
		{
			std::vector<uint8_t> visited(static_cast<size_t>(in_area.Count()));
			std::vector<int> group;

			for (int first = 0; first < in_area.Count(); ++first)
			{
				if (visited[static_cast<size_t>(first)] != 0 || in_isIn(first) == false)
				{
					continue;
				}

				group.assign(1, first);
				visited[static_cast<size_t>(first)] = 1;

				for (size_t next = 0; next < group.size(); ++next)
				{
					for (const IVec2& along : allSides)
					{
						const int beside = in_area.Beside(group[next], along);

						if (beside >= 0 && visited[static_cast<size_t>(beside)] == 0 && in_isIn(beside))
						{
							visited[static_cast<size_t>(beside)] = 1;
							group.push_back(beside);
						}
					}
				}

				in_visit(group);
			}
		}

		// The walls that a level cut goes through, by place
		struct Walls
		{
			enum Way : uint8_t
			{
				NONE,
				ALONG_X,
				ALONG_Z,

				// Where two meet
				CORNER,

				// As thick as it is long
				MASS,

				// Too small to say, such as a chimney breast, or nowhere near a room, such as a porch, so it goes with the wall it
				// is on
				LUMP,
			};

			std::vector<uint8_t> ways;

			// Which stretch it is part of, from 1, and how long each of those is
			std::vector<uint16_t> stretches;
			std::vector<int> lengths = { 0 };

			void AddStretch(const Area& in_area, const std::vector<int>& in_places)
			{
				for (const int place : in_places)
				{
					stretches[static_cast<size_t>(place)] = static_cast<uint16_t>(lengths.size());
				}

				const IVec2 extent = in_area.FindExtent(in_places);
				lengths.push_back(std::max(extent.x, extent.y));
			}
		};

		// in_isBesideRoom says so for a place
		template <typename IsBesideRoom>
		Walls FindWalls(const Area& in_area, std::vector<uint8_t> in_isCut, IsBesideRoom&& in_isBesideRoom)
		{
			const size_t placeCount = static_cast<size_t>(in_area.Count());
			const auto isCut = [&](int in_place)
			{
				return in_isCut[static_cast<size_t>(in_place)] != 0;
			};

			// Pillars are not walls, and stay as they are
			ForEachGroup(in_area, isCut, [&](const std::vector<int>& in_group)
			{
				const IVec2 extent = in_area.FindExtent(in_group);

				for (const int place : in_group)
				{
					in_isCut[static_cast<size_t>(place)] = std::max(extent.x, extent.y) >= shortestWall ? 1 : 2;
				}
			});

			for (uint8_t& value : in_isCut)
			{
				value = value == 1 ? 1 : 0;
			}

			// How far a wall goes through a place each way
			const auto findLength = [&](int in_place, const IVec2& in_along)
			{
				int length = 1;

				for (const IVec2& along : { in_along, -in_along })
				{
					for (int beside = in_area.Beside(in_place, along); beside >= 0 && isCut(beside); beside = in_area.Beside(beside, along))
					{
						++length;
					}
				}

				return length;
			};

			Walls walls;
			walls.ways.assign(placeCount, Walls::NONE);
			walls.stretches.assign(placeCount, 0);

			for (int place = 0; place < in_area.Count(); ++place)
			{
				if (isCut(place))
				{
					const int alongX = findLength(place, { 1, 0 });
					const int alongZ = findLength(place, { 0, 1 });

					const bool isAlongX = alongX >= shortestWall;
					const bool isAlongZ = alongZ >= shortestWall;

					walls.ways[static_cast<size_t>(place)] = isAlongX && isAlongZ ? Walls::CORNER : (isAlongX ? Walls::ALONG_X : (isAlongZ ? Walls::ALONG_Z : Walls::LUMP));
				}
			}

			const auto wayOf = [&](int in_place)
			{
				return walls.ways[static_cast<size_t>(in_place)];
			};

			for (const Walls::Way way : { Walls::ALONG_X, Walls::ALONG_Z })
			{
				ForEachGroup(in_area, [&](int in_place)
				{
					return wayOf(in_place) == way;
				}, [&](const std::vector<int>& in_group)
				{
					walls.AddStretch(in_area, in_group);
				});
			}

			// Too much of a corner to be one is something solid, which is a wall like any other
			ForEachGroup(in_area, [&](int in_place)
			{
				return wayOf(in_place) == Walls::CORNER;
			}, [&](const std::vector<int>& in_group)
			{
				const IVec2 extent = in_area.FindExtent(in_group);

				if (std::min(extent.x, extent.y) < shortestWall)
				{
					return;
				}

				walls.AddStretch(in_area, in_group);

				for (const int place : in_group)
				{
					walls.ways[static_cast<size_t>(place)] = Walls::MASS;
				}
			});

			std::vector<uint8_t> isBesideRoom(walls.lengths.size());

			for (int place = 0; place < in_area.Count(); ++place)
			{
				const uint16_t stretch = walls.stretches[static_cast<size_t>(place)];
				isBesideRoom[stretch] = isBesideRoom[stretch] != 0 || in_isBesideRoom(place) ? 1 : 0;
			}

			for (int place = 0; place < in_area.Count(); ++place)
			{
				uint16_t& stretch = walls.stretches[static_cast<size_t>(place)];

				if (stretch != 0 && isBesideRoom[stretch] == 0)
				{
					stretch = 0;
					walls.ways[static_cast<size_t>(place)] = Walls::LUMP;
				}
			}

			// Lumps take the nearest stretch
			std::vector<int> waiting;

			for (int place = 0; place < in_area.Count(); ++place)
			{
				if (walls.stretches[static_cast<size_t>(place)] != 0)
				{
					waiting.push_back(place);
				}
			}

			for (size_t next = 0; next < waiting.size(); ++next)
			{
				for (const IVec2& along : allSides)
				{
					const int beside = in_area.Beside(waiting[next], along);

					if (beside >= 0 && wayOf(beside) == Walls::LUMP && walls.stretches[static_cast<size_t>(beside)] == 0)
					{
						walls.stretches[static_cast<size_t>(beside)] = walls.stretches[static_cast<size_t>(waiting[next])];
						waiting.push_back(beside);
					}
				}
			}

			return walls;
		}

		// Works out one storey, from the rooms on it and everything of the building above some way up it
		class StoreyFinder
		{
		public:
			StoreyFinder(const RoomMap& in_rooms, const Joined& in_building, const Area& in_area, const std::vector<Inside>& in_insides) :
				rooms(in_rooms),
				building(in_building.blocks),
				area(in_area),
				insides(in_insides)
			{
			}

			Storey Find()
			{
				storey.floor = insides.front().floor;

				// The largest room says how high it is
				const Inside* largest = &insides.front();

				for (const Inside& inside : insides)
				{
					storey.rooms.push_back(inside.room);
					storey.floor = std::min(storey.floor, inside.floor);
					largest = SizeOf(inside) > SizeOf(*largest) ? &inside : largest;
				}

				FindRooms();
				FindStanding();

				const int highest = FindOpenLevel(*largest);
				storey.lid = highest;

				for (const Inside& inside : insides)
				{
					const int level = FindOpenLevel(inside);
					storey.lid = level >= highest - lidStep ? std::min(storey.lid, level) : storey.lid;
				}

				FindOver();
				FindStoreyWalls();
				FillColumns();
				FindHangings();
				FindOutside();

				return std::move(storey);
			}

		private:
			static size_t SizeOf(const Inside& in_inside) { return in_inside.columns.size(); }

			uint64_t SolidAt(int in_place) const { return rooms.solid[static_cast<size_t>(area.ColumnOf(in_place))]; }

			bool IsInRoom(int in_place) const { return storey.columns[static_cast<size_t>(in_place)].room != 0; }

			// Which places are in one of the rooms
			void FindRooms()
			{
				storey.columns.resize(static_cast<size_t>(area.Count()));

				for (const Inside& inside : insides)
				{
					for (const auto& [column, blocks] : inside.columns)
					{
						const IVec2 place = PlaceOf(column) - area.low;

						if (area.Has(place))
						{
							storey.columns[static_cast<size_t>(place.y * area.Width() + place.x)].room = static_cast<uint16_t>(inside.room);
						}
					}
				}
			}

			// What stands on the floor or on the ground outside, by place
			void FindStanding()
			{
				standing.resize(static_cast<size_t>(area.Count()));

				for (int place = 0; place < area.Count(); ++place)
				{
					const uint64_t solid = SolidAt(place) & BitsFrom(storey.floor - deepestGround, height);
					standing[static_cast<size_t>(place)] = FillRuns(solid & BitsFrom(storey.floor - deepestGround, storey.floor), solid);
				}
			}

			// Whether something solid at a level with nothing under it is over a doorway or a window, going by it being held up
			// close by on both sides
			bool IsOverDoorway(int in_place, int in_level) const
			{
				const auto isStanding = [&](int in_beside)
				{
					return HasBlock(standing[static_cast<size_t>(in_beside)], in_level);
				};

				for (const IVec2& along : { IVec2(1, 0), IVec2(0, 1) })
				{
					int across = 1;
					int endCount = 0;

					for (const IVec2& way : { along, -along })
					{
						int beside = area.Beside(in_place, way);

						while (beside >= 0 && across <= widestDoorway && isStanding(beside) == false && HasBlock(SolidAt(beside), in_level))
						{
							++across;
							beside = area.Beside(beside, way);
						}

						endCount += beside >= 0 && isStanding(beside) ? 1 : 0;
					}

					if (endCount == 2 && across <= widestDoorway)
					{
						return true;
					}
				}

				return false;
			}

			// The level a room can be cut open at with nothing left hanging over it
			int FindOpenLevel(const Inside& in_inside) const
			{
				const std::vector<RoomMap::ColumnBlocks>& columns = in_inside.columns;

				for (int level = in_inside.floor + 1; level < height; ++level)
				{
					int over = 0;

					for (const auto& [column, blocks] : columns)
					{
						const IVec2 at = PlaceOf(column) - area.low;

						if (area.Has(at) && HasBlock(rooms.solid[static_cast<size_t>(column)], level))
						{
							const int place = at.y * area.Width() + at.x;
							over += HasBlock(standing[static_cast<size_t>(place)], level) || IsOverDoorway(place, level) ? 0 : 1;
						}
					}

					if (static_cast<float>(over) > static_cast<float>(columns.size()) * (level < storey.floor + lowestLid ? 0.5f : leastOver))
					{
						return level;
					}
				}

				return in_inside.ceiling;
			}

			// The walls are what stands up to where it is cut open, and what is over the doorways in them
			void FindStoreyWalls()
			{
				const int top = storey.lid - 1;

				const auto isBesideRoom = [&](int in_place)
				{
					return std::any_of(allSides.begin(), allSides.end(), [&](const IVec2& in_along)
					{
						const int beside = area.Beside(in_place, in_along);
						return beside >= 0 && IsInRoom(beside);
					});
				};

				// Something else that stands next to it is not, such as the house next door
				const auto isPart = [&](int in_place)
				{
					return isBesideRoom(in_place) || (building[static_cast<size_t>(area.ColumnOf(in_place))] & BitsFrom(storey.lid, height)) != 0;
				};

				std::vector<uint8_t> isWall(static_cast<size_t>(area.Count()));

				for (int place = 0; place < area.Count(); ++place)
				{
					const bool isUp = HasBlock(SolidAt(place), top) && isPart(place);
					isWall[static_cast<size_t>(place)] = isUp && (HasBlock(standing[static_cast<size_t>(place)], top) || IsOverDoorway(place, top)) ? 1 : 0;
				}

				walls = FindWalls(area, std::move(isWall), isBesideRoom);
			}

			// It may be cut open lower than where the building was looked for above
			void FindOver()
			{
				std::vector<RoomMap::ColumnBlocks> seeds;

				for (int column = 0; column < columnCount; ++column)
				{
					if (building[static_cast<size_t>(column)] != 0)
					{
						seeds.emplace_back(column, building[static_cast<size_t>(column)]);
					}
				}

				// Joined to the ground at that height, so only what has something of the building over it is cut
				if (std::optional<Joined> over = FindJoined(rooms, seeds, storey.lid))
				{
					building = std::move(over->blocks);
				}
			}

			uint16_t AddGroup(std::vector<uint16_t> in_walls)
			{
				std::sort(in_walls.begin(), in_walls.end());
				in_walls.erase(std::unique(in_walls.begin(), in_walls.end()), in_walls.end());
				std::erase(in_walls, uint16_t{ 0 });

				for (size_t index = 1; index < storey.groups.size(); ++index)
				{
					if (storey.groups[index] == in_walls)
					{
						return static_cast<uint16_t>(index);
					}
				}

				storey.groups.push_back(std::move(in_walls));

				return static_cast<uint16_t>(storey.groups.size() - 1);
			}

			void FillColumns()
			{
				storey.wallLengths = walls.lengths;
				storey.groups.assign(1, {});

				for (int place = 0; place < area.Count(); ++place)
				{
					const uint64_t over = building[static_cast<size_t>(area.ColumnOf(place))] & BitsFrom(storey.lid, height);
					const bool isWall = walls.ways[static_cast<size_t>(place)] != Walls::NONE;
					storey.columns[static_cast<size_t>(place)].open = over != 0 || isWall ? static_cast<uint8_t>(storey.lid) : Storey::uncut;
				}

				// A room with a much lower ceiling than the rest is still open at the top
				for (const Inside& inside : insides)
				{
					if (inside.ceiling >= storey.lid)
					{
						continue;
					}

					for (const auto& [column, blocks] : inside.columns)
					{
						const IVec2 place = PlaceOf(column) - area.low;

						if (area.Has(place))
						{
							storey.columns[static_cast<size_t>(place.y * area.Width() + place.x)].open = static_cast<uint8_t>(inside.ceiling);
						}
					}
				}

				std::vector<uint16_t> groupOf(walls.lengths.size());

				for (size_t wall = 1; wall < groupOf.size(); ++wall)
				{
					groupOf[wall] = AddGroup({ static_cast<uint16_t>(wall) });
				}

				for (int place = 0; place < area.Count(); ++place)
				{
					if (walls.stretches[static_cast<size_t>(place)] != 0)
					{
						storey.columns[static_cast<size_t>(place)].group = groupOf[walls.stretches[static_cast<size_t>(place)]];
					}
				}

				// A corner stands for as long as any wall that goes into it does
				ForEachGroup(area, [&](int in_place)
				{
					return walls.ways[static_cast<size_t>(in_place)] == Walls::CORNER;
				}, [&](const std::vector<int>& in_group)
				{
					std::vector<uint16_t> beside;

					for (const int place : in_group)
					{
						for (const IVec2& along : allSides)
						{
							const int next = area.Beside(place, along);
							beside.push_back(next >= 0 ? walls.stretches[static_cast<size_t>(next)] : uint16_t{ 0 });
						}
					}

					const uint16_t group = AddGroup(std::move(beside));

					for (const int place : in_group)
					{
						storey.columns[static_cast<size_t>(place)].group = storey.groups[group].empty() ? uint16_t{ 0 } : group;
					}
				});
			}

			// Whatever has nothing under it goes with what it hangs on, or it would be left in the air
			void FindHangings()
			{
				std::vector<uint64_t> left(static_cast<size_t>(area.Count()));

				for (int place = 0; place < area.Count(); ++place)
				{
					left[static_cast<size_t>(place)] = storey.columns[static_cast<size_t>(place)].group != 0 ? 0 : SolidAt(place) & BitsFrom(storey.floor, storey.lid) & ~standing[static_cast<size_t>(place)];
				}

				std::vector<uint64_t> blocks(left.size());
				std::vector<int> places;

				for (int first = 0; first < area.Count(); ++first)
				{
					while (left[static_cast<size_t>(first)] != 0)
					{
						places.clear();
						TakeJoined(first, left, blocks, places);
						AddHanging(places, blocks);

						for (const int place : places)
						{
							blocks[static_cast<size_t>(place)] = 0;
						}
					}
				}
			}

			// Blocks that touch these from the next column, if only at an edge as those of a sloping roof do
			static uint64_t FindTouching(uint64_t in_blocks)
			{
				return in_blocks | in_blocks << 1 | in_blocks >> 1;
			}

			// Moves the lowest block of a place, and everything joined to it, from what is left
			void TakeJoined(int in_first, std::vector<uint64_t>& inout_left, std::vector<uint64_t>& out_blocks, std::vector<int>& out_places) const
			{
				// What each place was reached at since it was last looked at
				std::vector<std::pair<int, uint64_t>> waiting = { { in_first, uint64_t{ 1 } << LowestBit(inout_left[static_cast<size_t>(in_first)]) } };

				while (waiting.empty() == false)
				{
					const auto [place, reached] = waiting.back();
					waiting.pop_back();

					uint64_t& left = inout_left[static_cast<size_t>(place)];
					uint64_t& blocks = out_blocks[static_cast<size_t>(place)];
					const uint64_t taken = FillRuns(reached & left, left);

					if (taken == 0)
					{
						continue;
					}

					if (blocks == 0)
					{
						out_places.push_back(place);
					}

					blocks |= taken;
					left &= ~taken;

					for (const IVec2& along : allSides)
					{
						const bool isCorner = along.x != 0 && along.y != 0;

						if (const int beside = area.Beside(place, along); beside >= 0)
						{
							waiting.emplace_back(beside, isCorner ? taken : FindTouching(taken));
						}
					}
				}
			}

			void AddHanging(const std::vector<int>& in_places, const std::vector<uint64_t>& in_blocks)
			{
				Storey::Hanging hanging;
				std::vector<int> posts;
				int insideCount = 0;
				bool isOnCeiling = false;
				bool isHeldUp = false;
				bool isOnStoreyBelow = false;

				for (const int place : in_places)
				{
					const uint64_t blocks = in_blocks[static_cast<size_t>(place)];

					hanging.blocks.emplace_back(place, blocks);
					isOnCeiling = isOnCeiling || (HasBlock(blocks, storey.lid - 1) && HasBlock(SolidAt(place), storey.lid));
					insideCount += IsInRoom(place) ? 1 : 0;

					for (const IVec2& along : columnSides)
					{
						const int beside = area.Beside(place, along);

						if (beside < 0)
						{
							continue;
						}

						const uint64_t solid = SolidAt(beside);

						if (const uint16_t wall = storey.columns[static_cast<size_t>(beside)].group; wall != 0)
						{
							if ((solid & blocks) != 0)
							{
								const std::vector<uint16_t>& group = storey.groups[wall];
								hanging.walls.insert(hanging.walls.end(), group.begin(), group.end());
							}

							continue;
						}

						isOnStoreyBelow = isOnStoreyBelow || (solid & FindTouching(blocks) & BitsFrom(0, storey.floor)) != 0;

						if (const uint64_t stands = standing[static_cast<size_t>(beside)] & BitsFrom(storey.floor, storey.lid); (stands & FindTouching(blocks)) != 0)
						{
							isHeldUp = true;

							// Anything lower only happens to be next to it, such as a hedge
							if (IsInRoom(beside) == false && std::popcount(stands) >= standingHeight)
							{
								posts.push_back(beside);
							}
						}
					}

					// The top of a post it is right over
					if (IsInRoom(place) == false && std::popcount(standing[static_cast<size_t>(place)] & BitsFrom(storey.floor, storey.lid)) >= standingHeight)
					{
						posts.push_back(place);
					}
				}

				const bool isInside = insideCount * 2 > static_cast<int>(in_places.size());

				// Furniture on legs of its own stays, such as a table, and so does the top of what is over a door down below. So does
				// whatever has nothing to do with the building, such as a tree
				if (isOnCeiling == false && (isOnStoreyBelow || (isInside && isHeldUp) || hanging.walls.empty()))
				{
					return;
				}

				if (isOnCeiling)
				{
					hanging.walls.clear();
				}

				std::sort(hanging.walls.begin(), hanging.walls.end());
				hanging.walls.erase(std::unique(hanging.walls.begin(), hanging.walls.end()), hanging.walls.end());

				std::sort(posts.begin(), posts.end());
				posts.erase(std::unique(posts.begin(), posts.end()), posts.end());

				for (const int post : posts)
				{
					hanging.blocks.emplace_back(post, standing[static_cast<size_t>(post)] & BitsFrom(storey.floor, storey.lid));
				}

				for (const auto& [place, blocks] : hanging.blocks)
				{
					Storey::Column& column = storey.columns[static_cast<size_t>(place)];
					column.open = std::min(column.open, static_cast<uint8_t>(storey.lid));
				}

				storey.hangings.push_back(std::move(hanging));
			}

			// Everywhere that can be got to from the side of the area without going through a wall. Anything else that is in no
			// room, such as a pillar, goes with the one it is in the middle of
			void FindOutside()
			{
				std::vector<int> waiting;

				const auto isNowhere = [&](int in_place)
				{
					return IsInRoom(in_place) == false && walls.ways[static_cast<size_t>(in_place)] == Walls::NONE && storey.columns[static_cast<size_t>(in_place)].isOutside == false;
				};

				const auto spread = [&](auto&& in_take)
				{
					for (size_t next = 0; next < waiting.size(); ++next)
					{
						for (const IVec2& along : columnSides)
						{
							const int beside = area.Beside(waiting[next], along);

							if (beside >= 0 && isNowhere(beside))
							{
								in_take(storey.columns[static_cast<size_t>(beside)], storey.columns[static_cast<size_t>(waiting[next])]);
								waiting.push_back(beside);
							}
						}
					}

					waiting.clear();
				};

				for (int place = 0; place < area.Count(); ++place)
				{
					const IVec2 at = area.PlaceOf(place) + area.low;

					if ((at.x == area.low.x || at.y == area.low.y || at.x == area.high.x - 1 || at.y == area.high.y - 1) && isNowhere(place))
					{
						storey.columns[static_cast<size_t>(place)].isOutside = true;
						waiting.push_back(place);
					}
				}

				spread([](Storey::Column& out_column, const Storey::Column&)
				{
					out_column.isOutside = true;
				});

				for (int place = 0; place < area.Count(); ++place)
				{
					if (IsInRoom(place))
					{
						waiting.push_back(place);
					}
				}

				spread([](Storey::Column& out_column, const Storey::Column& in_from)
				{
					out_column.room = in_from.room;
				});
			}

			const RoomMap& rooms;
			std::vector<uint64_t> building;
			const Area& area;
			const std::vector<Inside>& insides;

			Storey storey;
			Walls walls;
			std::vector<uint64_t> standing;
		};

		// Every way from a storey to somewhere that is no part of the building
		void AddDoors(const RoomMap& in_rooms, const std::vector<Inside>& in_insides, const std::vector<int>& in_all, std::vector<Door>& inout_doors)
		{
			struct Found
			{
				Door door;
				double count = 0.0;
			};

			std::vector<Found> found;

			for (const Inside& inside : in_insides)
			{
				const int level = inside.floor + doorLevel;

				for (const auto& [column, blocks] : inside.columns)
				{
					for (const IVec2& side : columnSides)
					{
						const int beside = HasBlock(blocks, level) ? ColumnBeside(column, side) : -1;
						const int room = beside >= 0 ? in_rooms.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(beside, level))] : 0;

						if (room == 0 || std::find(in_all.begin(), in_all.end(), room) != in_all.end())
						{
							continue;
						}

						const IVec2 place = PlaceOf(column);
						const glm::dvec3 middle(place.x + 0.5 + side.x * 0.5, inside.floor, place.y + 0.5 + side.y * 0.5);

						const auto same = std::find_if(found.begin(), found.end(), [&](const Found& in_other)
						{
							return in_other.door.out == side && glm::distance(in_other.door.middle / in_other.count, middle) < doorReach;
						});

						if (same == found.end())
						{
							found.push_back({ { middle, side }, 1.0 });
							continue;
						}

						same->door.middle += middle;
						same->count += 1.0;
					}
				}
			}

			for (Found& each : found)
			{
				each.door.middle /= each.count;
				inout_doors.push_back(each.door);
			}
		}
	}

	std::vector<Building> FindBuildings(const RoomMap& in_rooms)
	{
		struct Found
		{
			Joined blocks;
			std::vector<Inside> insides;
		};

		std::vector<Found> found;

		for (size_t room = 1; room < in_rooms.rooms.size(); ++room)
		{
			const RoomMap::Room& here = in_rooms.rooms[room];

			if (here.isOpen || here.isSunken || here.columns.empty())
			{
				continue;
			}

			for (Inside& inside : FindLevels(in_rooms, static_cast<int>(room)))
			{
				std::vector<RoomMap::ColumnBlocks> seeds;

				for (const auto& [column, blocks] : inside.columns)
				{
					const int top = HighestBit(blocks) + 1;

					if (top < height)
					{
						seeds.emplace_back(column, uint64_t{ 1 } << top);
					}
				}

				std::optional<Joined> over = FindJoined(in_rooms, seeds, inside.ceiling);

				if (over.has_value() == false)
				{
					continue;
				}

				// The same building as any other room that has some of the same blocks over it
				const auto same = std::find_if(found.begin(), found.end(), [&](const Found& in_other)
				{
					for (size_t column = 0; column < columnCount; ++column)
					{
						if ((in_other.blocks.blocks[column] & over->blocks[column]) != 0)
						{
							return true;
						}
					}

					return false;
				});

				if (same == found.end())
				{
					found.push_back({ std::move(*over), { std::move(inside) } });
					continue;
				}

				same->insides.push_back(std::move(inside));

				if (over->from < same->blocks.from)
				{
					same->blocks = std::move(*over);
				}
			}
		}

		std::vector<Building> buildings;

		for (Found& each : found)
		{
			Building building;
			building.low = glm::max(IVec2(each.blocks.low.x, each.blocks.low.z) - furthestOut, IVec2(0));
			building.high = glm::min(IVec2(each.blocks.high.x, each.blocks.high.z) + furthestOut, IVec2(width));
			building.top = each.blocks.high.y;

			// The room over the most of it
			std::vector<int> above(in_rooms.rooms.size());

			for (int column = 0; column < columnCount; ++column)
			{
				const uint64_t blocks = each.blocks.blocks[static_cast<size_t>(column)];
				const int top = blocks != 0 ? HighestBit(blocks) + 1 : height;

				if (top < height)
				{
					++above[in_rooms.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, top))]];
				}
			}

			above[0] = 0;

			for (const Inside& inside : each.insides)
			{
				above[static_cast<size_t>(inside.room)] = 0;
			}

			building.around = static_cast<int>(std::max_element(above.begin(), above.end()) - above.begin());
			building.around = in_rooms.rooms[static_cast<size_t>(building.around)].isOpen ? 0 : building.around;

			std::sort(each.insides.begin(), each.insides.end(), [](const Inside& in_a, const Inside& in_b)
			{
				return in_a.floor < in_b.floor;
			});

			const Area area = { building.low, building.high };
			std::vector<int> all;

			for (const Inside& inside : each.insides)
			{
				all.push_back(inside.room);
			}

			for (size_t first = 0; first < each.insides.size();)
			{
				size_t last = first + 1;

				while (last < each.insides.size() && each.insides[last].floor <= each.insides[first].floor + storeyStep)
				{
					++last;
				}

				const std::vector<Inside> insides(std::make_move_iterator(each.insides.begin() + static_cast<ptrdiff_t>(first)), std::make_move_iterator(each.insides.begin() + static_cast<ptrdiff_t>(last)));
				building.storeys.push_back(StoreyFinder(in_rooms, each.blocks, area, insides).Find());
				AddDoors(in_rooms, insides, all, building.doors);
				first = last;
			}

			buildings.push_back(std::move(building));
		}

		return buildings;
	}
}
