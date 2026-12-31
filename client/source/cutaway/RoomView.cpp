#include "cutaway/RoomView.hpp"

#include "SceneShared.hlsli"
#include "cutaway/RoomLight.hpp"
#include "world/ColumnValues.hpp"

#include <algorithm>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr int columnCount = RoomMap::columnCount;

		static_assert(width == shader::cutawaySize, "The rooms and what is drawn of them share their columns");

		// How much sun there is in the room the player is in
		constexpr float roomSun = 0.6f;

		// How near something in a room has to be to cast a shadow, in metres. With the roof off there is nothing for the sun to
		// come in under, and the shadow of a whole wall would leave a patch of light with no window to explain it
		constexpr float roomShadows = 1.5f;

		// How far a low edge goes round what is shown past the ways out, which covers the thickness of its walls
		constexpr int edgeReach = 2;

		int LowOf(uint32_t in_value)
		{
			return static_cast<int>(in_value & shader::cutawayHeightMask);
		}

		int HighOf(uint32_t in_value)
		{
			return static_cast<int>((in_value >> shader::cutawayHighShift) & shader::cutawayHeightMask);
		}

		uint32_t MakeColumn(int in_low, int in_high)
		{
			return static_cast<uint32_t>(std::clamp(in_low, 0, height)) | static_cast<uint32_t>(std::clamp(in_high, 0, height)) << shader::cutawayHighShift;
		}

		uint32_t* LayerOf(CutawayMap& inout_map, int in_layer)
		{
			return inout_map.columns.data() + static_cast<size_t>(in_layer) * columnCount;
		}

		const uint32_t* LayerOf(const CutawayMap& in_map, int in_layer)
		{
			return in_map.columns.data() + static_cast<size_t>(in_layer) * columnCount;
		}

		// Finds the box of the columns in a layer that have anything in them
		void FindLayerBox(CutawayMap& inout_map, int in_layer)
		{
			IVec3 low(width, height, width);
			IVec3 high(0);

			for (int column = 0; column < columnCount; ++column)
			{
				const uint32_t value = LayerOf(inout_map, in_layer)[column];

				if (value != 0)
				{
					const IVec3 place(column % width, LowOf(value), column / width);
					low = glm::min(low, place);
					high = glm::max(high, IVec3(place.x + 1, HighOf(value), place.z + 1));
				}
			}

			inout_map.lows[static_cast<size_t>(in_layer)] = low;
			inout_map.highs[static_cast<size_t>(in_layer)] = high;
		}

		// How far each column is from one with another value
		std::vector<int> FindReach(const std::vector<uint32_t>& in_values)
		{
			std::vector<int> reach(columnCount, shader::cutawayReachMask);

			const auto take = [&](int in_x, int in_z, int in_besideX, int in_besideZ)
			{
				const int x = in_x + in_besideX;
				const int z = in_z + in_besideZ;

				if (x < 0 || z < 0 || x >= width || z >= width)
				{
					return;
				}

				const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(in_x, in_z));
				const size_t beside = static_cast<size_t>(RoomMap::ColumnIndex(x, z));

				reach[column] = std::min(reach[column], in_values[beside] == in_values[column] ? reach[beside] + 1 : 1);
			};

			for (int z = 0; z < width; ++z)
			{
				for (int x = 0; x < width; ++x)
				{
					take(x, z, -1, 0);
					take(x, z, -1, -1);
					take(x, z, 0, -1);
					take(x, z, 1, -1);
				}
			}

			for (int z = width - 1; z >= 0; --z)
			{
				for (int x = width - 1; x >= 0; --x)
				{
					take(x, z, 1, 0);
					take(x, z, 1, 1);
					take(x, z, 0, 1);
					take(x, z, -1, 1);
				}
			}

			return reach;
		}

		// How far a ray can go in one step from each column of a space, written into the columns themselves
		void AddReach(CutawayMap& inout_map, int in_layer)
		{
			const auto first = inout_map.columns.begin() + static_cast<ptrdiff_t>(in_layer) * columnCount;

			std::vector<uint32_t> values(first, first + columnCount);
			const std::vector<int> reach = FindReach(values);

			for (uint32_t& value : values)
			{
				value = LowOf(value) != HighOf(value) && (value >> shader::cutawayWallShift) == 0 ? 1 : 0;
			}

			const std::vector<int> clear = FindReach(values);

			for (size_t column = 0; column < values.size(); ++column)
			{
				uint32_t& value = *(first + static_cast<ptrdiff_t>(column));

				value |= static_cast<uint32_t>(reach[column]) << shader::cutawayReachShift;
				value |= static_cast<uint32_t>(values[column] != 0 ? clear[column] : 0) << shader::cutawayClearShift;
			}
		}

		// Adds the room, or the space around it, to what rays from the camera are cut by
		void AddSpace(CutawayMap& inout_map, int in_layer, const RoomMap& in_rooms, const RoomShape& in_shape)
		{
			uint32_t* const columns = LayerOf(inout_map, in_layer);

			for (int column = 0; column < columnCount; ++column)
			{
				const Part part = in_shape.parts[static_cast<size_t>(column)];

				if (part == Part::OUTSIDE)
				{
					continue;
				}

				const int floor = in_shape.floors[static_cast<size_t>(column)];
				const int ceiling = in_shape.ceilings[static_cast<size_t>(column)];

				// What is over a way through the wall goes with the wall, so it is asked up near the ceiling
				const bool isWall = part == Part::EDGE || (part == Part::DOORWAY && HasBlock(in_rooms.solid[static_cast<size_t>(column)], std::max(ceiling - 2, 0)));

				// A wall is drawn a block higher than the room, which is where what is over the room was cut
				columns[column] = MakeColumn(floor, isWall ? ceiling + 1 : ceiling) | FindWallSides(in_shape, column) << shader::cutawayWallShift;
			}

			FindLayerBox(inout_map, in_layer);
			AddReach(inout_map, in_layer);
			inout_map.layers |= 1 << in_layer;
		}

		// Adds what is just past the ways out as the space around the room, cut down to a low edge so none of it hides the room
		// or a turn in the way there. Gives back how far away each column of it is
		std::vector<int> AddAhead(CutawayMap& inout_map, const RoomMap& in_rooms, const RoomPlace& in_place)
		{
			std::vector<int> distances;
			RoomShape shape = FindRoomShape(in_rooms, FindAhead(in_rooms, in_place.whole, in_place.ahead, distances));

			for (size_t column = 0; column < columnCount; ++column)
			{
				shape.ceilings[column] = std::min(shape.ceilings[column], shape.floors[column] + in_place.edge);

				// Nothing here is a wall to be cut any lower
				shape.parts[column] = shape.parts[column] == Part::OUTSIDE ? Part::OUTSIDE : Part::INSIDE;
			}

			AddSpace(inout_map, shader::cutawaySpaceLayer, in_rooms, shape);

			// The walls are as far away as what is beside them
			SpreadLowest(distances, edgeReach, true);

			return distances;
		}

		// Adds which columns the room has, and where it ends
		void AddFloor(CutawayMap& inout_map, const RoomShape& in_shape, int in_lid)
		{
			uint32_t* const columns = LayerOf(inout_map, shader::cutawayLightLayer);

			const auto isRoom = [&](int in_column)
			{
				const Part part = in_column >= 0 ? in_shape.parts[static_cast<size_t>(in_column)] : Part::OUTSIDE;
				return part != Part::OUTSIDE && part != Part::EDGE;
			};

			for (int column = 0; column < columnCount; ++column)
			{
				if (isRoom(column) == false)
				{
					continue;
				}

				columns[column] = MakeColumn(in_shape.floors[static_cast<size_t>(column)], std::min(in_shape.ceilings[static_cast<size_t>(column)], in_lid));

				for (size_t side = 0; side < columnSides.size(); ++side)
				{
					columns[column] |= isRoom(ColumnBeside(column, columnSides[side])) ? 0u : 1u << (static_cast<uint32_t>(shader::cutawayBorderShift) + side);
				}
			}
		}

		// The walls of the storey the player is on, from where they are cut down to
		std::vector<RoomMap::ColumnBlocks> FindCutWalls(const RoomPlace& in_place)
		{
			std::vector<RoomMap::ColumnBlocks> walls;

			for (int z = in_place.building->low.y; z < in_place.building->high.y; ++z)
			{
				for (int x = in_place.building->low.x; x < in_place.building->high.x; ++x)
				{
					const Storey::Column& column = in_place.storey->columns[static_cast<size_t>(in_place.building->ColumnIndex(x, z))];

					if (column.group != 0 && column.room == 0)
					{
						walls.emplace_back(RoomMap::ColumnIndex(x, z), BitsFrom(in_place.storey->floor + in_place.edge, height));
					}
				}
			}

			return walls;
		}
	}

	int FindSpaceOver(const RoomMap& in_rooms, int in_room)
	{
		std::vector<int> above(in_rooms.rooms.size());

		for (const auto& [column, blocks] : in_rooms.rooms[static_cast<size_t>(in_room)].columns)
		{
			const int top = HighestBit(blocks) + 1;

			if (top < height)
			{
				++above[in_rooms.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, top))]];
			}
		}

		above[0] = 0;

		const int most = static_cast<int>(std::max_element(above.begin(), above.end()) - above.begin());

		return in_rooms.rooms[static_cast<size_t>(most)].isOpen ? 0 : most;
	}

	CutawayMap MakeRoomMap(const RoomMap& in_rooms, const RoomShape& in_shape, const RoomPlace& in_place)
	{
		CutawayMap map;
		map.minBlock = in_rooms.minBlock;
		map.edge = in_place.edge;
		map.columns.assign(static_cast<size_t>(columnCount) * CutawayMap::layerCount, 0);

		LightPlace light;

		if (in_place.columns.empty() == false)
		{
			map.sun = roomSun;
			map.shadowReach = roomShadows;
			map.outside = shader::roomLightOutside;

			light.room = in_place.columns;
			light.room.insert(light.room.end(), in_place.below.begin(), in_place.below.end());
			light.openLight = shader::roomLightOutside;
		}

		if (in_place.isAlone)
		{
			AddSpace(map, in_place.ahead > 0 ? shader::cutawayRoomLayer : shader::cutawaySpaceLayer, in_rooms, in_shape);

			if (in_place.ahead > 0)
			{
				light.distances = AddAhead(map, in_rooms, in_place);
				light.ahead = in_place.ahead;
			}
		}
		else if (in_place.isSunken)
		{
			AddSpace(map, shader::cutawayRoomLayer, in_rooms, in_shape);
		}

		if (in_place.around != 0)
		{
			AddSpace(map, shader::cutawaySpaceLayer, in_rooms, FindRoomShape(in_rooms, in_rooms.rooms[static_cast<size_t>(in_place.around)].columns));
			light.open.push_back(in_place.around);
		}

		for (size_t room = 1; room < in_rooms.rooms.size(); ++room)
		{
			// Steps down into the ground are as light as whatever they go down from
			const RoomMap::Room& here = in_rooms.rooms[room];
			const bool isUnderAround = in_place.around != 0 && here.isSunken && here.isOpen == false && FindSpaceOver(in_rooms, static_cast<int>(room)) == in_place.around;

			if (here.isOpen || isUnderAround)
			{
				light.open.push_back(static_cast<int>(room));
			}
		}

		if (in_place.storey != nullptr)
		{
			light.cutWalls = FindCutWalls(in_place);
		}

		AddFloor(map, in_shape, in_place.storey != nullptr ? in_place.storey->lid : height);
		map.lights = MakeRoomLight(in_rooms, light);

		return map;
	}

	bool IsInDrawnSpace(const CutawayMap& in_map, const glm::i64vec3& in_block)
	{
		const glm::i64vec3 place = in_block - in_map.minBlock;
		const bool isInside = RoomMap::IsInside(place);

		// Somewhere on the way out of the dark is enough, whether that is at its feet or over them
		if (isInside && in_map.lights.empty() == false)
		{
			const int64_t index = RoomMap::BlockIndex(RoomMap::ColumnIndex(static_cast<int>(place.x), static_cast<int>(place.z)), static_cast<int>(place.y));

			if (in_map.lights[static_cast<size_t>(index)] == 0 && in_map.lights[static_cast<size_t>(index + (place.y + 1 < height ? 1 : 0))] == 0)
			{
				return false;
			}
		}

		if ((in_map.layers & (1 << shader::cutawaySpaceLayer)) == 0)
		{
			return true;
		}

		if (isInside == false)
		{
			return false;
		}

		const int column = RoomMap::ColumnIndex(static_cast<int>(place.x), static_cast<int>(place.z));

		for (int layer = 0; layer < shader::cutawayCutLayers; ++layer)
		{
			const uint32_t value = (in_map.layers & (1 << layer)) != 0 ? LayerOf(in_map, layer)[column] : 0;

			// Things stand a little into the floor or over it where that is rough
			if (LowOf(value) < HighOf(value) && place.y >= LowOf(value) - 1 && place.y <= HighOf(value))
			{
				return true;
			}
		}

		return false;
	}
}
