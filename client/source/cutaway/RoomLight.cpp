#include "cutaway/RoomLight.hpp"

#include "SceneShared.hlsli"
#include "world/ColumnValues.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr size_t columnCount = RoomMap::columnCount;

		// Some of the blocks of every column
		using Blocks = std::vector<uint64_t>;

		// How light it is each block further into a dark room, as a share of what comes in. It is as good as dark after that
		constexpr std::array<float, 6> intoRoom = { 0.7f, 0.5f, 0.33f, 0.2f, 0.11f, 0.05f };

		// How light the last of what is shown past the ways out of a room in the ground is, as a share of the first of it.
		// Further than that is no lighter
		constexpr float darkestAhead = 0.12f;

		// How many blocks into places too small to be a room the light of the room beside them goes for nothing
		constexpr int gapReach = 4;

		// How far into whatever stands in a dark room it is dark as well, which is seen where that is cut through
		constexpr int darkReach = 6;

		uint8_t MakeLight(float in_light, int in_kind)
		{
			const int light = static_cast<int>(std::lround(std::clamp(in_light, 0.0f, 1.0f) * shader::roomLightMask));
			return static_cast<uint8_t>(light | in_kind << shader::roomLightKindShift);
		}

		// The blocks that touch some others, and those
		Blocks FindBeside(const Blocks& in_blocks)
		{
			Blocks beside(columnCount);

			for (int z = 0; z < width; ++z)
			{
				for (int x = 0; x < width; ++x)
				{
					const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(x, z));
					const uint64_t here = in_blocks[column];

					uint64_t found = here | here << 1 | here >> 1;

					found |= x > 0 ? in_blocks[column - 1] : 0;
					found |= x < width - 1 ? in_blocks[column + 1] : 0;
					found |= z > 0 ? in_blocks[column - width] : 0;
					found |= z < width - 1 ? in_blocks[column + width] : 0;

					beside[column] = found;
				}
			}

			return beside;
		}

		void SetLight(std::vector<uint8_t>& inout_lights, const Blocks& in_blocks, uint8_t in_light)
		{
			for (size_t column = 0; column < columnCount; ++column)
			{
				for (uint64_t left = in_blocks[column]; left != 0; left &= left - 1)
				{
					inout_lights[column * height + static_cast<size_t>(LowestBit(left))] = in_light;
				}
			}
		}

		void AddRoom(Blocks& inout_blocks, const std::vector<RoomMap::ColumnBlocks>& in_columns)
		{
			for (const auto& [column, blocks] : in_columns)
			{
				inout_blocks[static_cast<size_t>(column)] |= blocks;
			}
		}

		// Keeps the blocks that are in another set as well
		void Keep(Blocks& inout_blocks, const Blocks& in_kept)
		{
			for (size_t column = 0; column < columnCount; ++column)
			{
				inout_blocks[column] &= in_kept[column];
			}
		}

		void Add(Blocks& inout_blocks, const Blocks& in_added)
		{
			for (size_t column = 0; column < columnCount; ++column)
			{
				inout_blocks[column] |= in_added[column];
			}
		}

		// Whatever is in a block is as light as what touches it
		void SetLightWithin(const RoomMap& in_rooms, std::vector<uint8_t>& inout_lights, const Blocks& in_blocks, uint8_t in_light, int in_reach = 1)
		{
			Blocks blocks = in_blocks;

			for (int step = 0; step < in_reach; ++step)
			{
				blocks = FindBeside(blocks);
				Keep(blocks, in_rooms.solid);
			}

			SetLight(inout_lights, blocks, in_light);
			SetLight(inout_lights, in_blocks, in_light);
		}

		// The light that comes in from somewhere, a step at a time and the furthest first, as what is nearer is written over it
		void SetLightFrom(const RoomMap& in_rooms, std::vector<uint8_t>& inout_lights, const Blocks& in_from, const Blocks& in_dark, float in_light, int in_kind)
		{
			std::array<Blocks, intoRoom.size() + 1> reached;
			reached[0] = in_from;

			for (size_t step = 0; step < intoRoom.size(); ++step)
			{
				reached[step + 1] = FindBeside(reached[step]);
				Keep(reached[step + 1], in_dark);
			}

			for (size_t step = intoRoom.size(); step > 0; --step)
			{
				SetLightWithin(in_rooms, inout_lights, reached[step], MakeLight(in_light * intoRoom[step - 1], in_kind));
			}
		}
	}

	std::vector<uint8_t> MakeRoomLight(const RoomMap& in_rooms, const LightPlace& in_place)
	{
		std::vector<uint8_t> lights(columnCount * height, MakeLight(in_place.openLight, shader::roomLightOpen));

		Blocks room(columnCount);
		AddRoom(room, in_place.room);

		// Every room that is not open to the sky
		Blocks covered(columnCount);
		Blocks open(columnCount);
		Blocks named(columnCount);

		for (size_t index = 1; index < in_rooms.rooms.size(); ++index)
		{
			const bool isOpen = std::find(in_place.open.begin(), in_place.open.end(), static_cast<int>(index)) != in_place.open.end();

			AddRoom(isOpen ? open : covered, in_rooms.rooms[index].columns);
			AddRoom(named, in_rooms.rooms[index].columns);
		}

		if (in_place.distances.empty() == false)
		{
			for (size_t column = 0; column < columnCount; ++column)
			{
				const int distance = in_place.distances[column];
				const float along = distance == noValue ? 1.0f : std::min(static_cast<float>(distance) / static_cast<float>(in_place.ahead), 1.0f);
				const float light = in_place.openLight * (1.0f - (1.0f - darkestAhead) * along);

				// No sun comes in where there is something over it, whether that is drawn or not
				for (int y = 0; y < height; ++y)
				{
					lights[column * height + static_cast<size_t>(y)] = MakeLight(light, HasBlock(covered[column], y) ? shader::roomLightCovered : shader::roomLightOpen);
				}
			}

			SetLightWithin(in_rooms, lights, room, MakeLight(1.0f, shader::roomLightRoom));

			return lights;
		}

		// Gaps too small to be anywhere are part of whichever of the two they are beside
		Blocks gaps(columnCount);

		for (size_t column = 0; column < columnCount; ++column)
		{
			gaps[column] = ~(in_rooms.solid[column] | named[column]);
		}

		for (Blocks* const blocks : { &room, &open })
		{
			for (int step = 0; step < gapReach; ++step)
			{
				Blocks beside = FindBeside(*blocks);
				Keep(beside, gaps);
				Add(*blocks, beside);
			}
		}

		Blocks dark(columnCount);

		for (size_t column = 0; column < columnCount; ++column)
		{
			dark[column] = (covered[column] | gaps[column]) & ~(room[column] | open[column]);
		}

		const bool isInRoom = in_place.room.empty() == false;

		SetLightWithin(in_rooms, lights, dark, 0, darkReach);
		SetLightFrom(in_rooms, lights, open, dark, in_place.openLight, isInRoom ? shader::roomLightRoom : shader::roomLightOpen);
		SetLightWithin(in_rooms, lights, open, MakeLight(in_place.openLight, shader::roomLightOpen));

		if (isInRoom)
		{
			SetLightFrom(in_rooms, lights, room, dark, 1.0f, shader::roomLightRoom);
			SetLightWithin(in_rooms, lights, room, MakeLight(1.0f, shader::roomLightRoom));
		}

		Blocks cutWalls(columnCount);
		AddRoom(cutWalls, in_place.cutWalls);
		SetLight(lights, cutWalls, MakeLight(in_place.openLight, shader::roomLightOpen));

		return lights;
	}
}
