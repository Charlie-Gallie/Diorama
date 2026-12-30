#include "TestHouse.hpp"

#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

using namespace solar;

namespace
{
	// In blocks. Everything below is measured from this corner, with the ground ending at 0
	constexpr int cornerX = -6;
	constexpr int cornerZ = 24;

	constexpr int width = 42;
	constexpr int depth = 37;
	constexpr int houseHeight = 12;
	constexpr int cellarFloor = -16;
	constexpr int cellarHeight = 10;

	// Everything it changes lies inside this, from the same corner
	constexpr int minX = -2;
	constexpr int maxX = 72;
	constexpr int minY = cellarFloor - 1;
	constexpr int maxY = houseHeight + 3;
	constexpr int minZ = -2;
	constexpr int maxZ = 76;

	// Open space, up to but not including its far corner
	struct Space
	{
		int minX = 0;
		int minZ = 0;
		int maxX = 0;
		int maxZ = 0;
		int floor = 0;
		int height = 0;

		bool Holds(int in_x, int in_z, int in_margin = 0) const
		{
			return in_x >= minX - in_margin && in_x < maxX + in_margin && in_z >= minZ - in_margin && in_z < maxZ + in_margin;
		}

		bool Holds(int in_x, int in_y, int in_z, int in_margin) const
		{
			return Holds(in_x, in_z, in_margin) && in_y >= floor - in_margin && in_y < floor + height + in_margin;
		}
	};

	constexpr Space largeRoom = { .minX = 1, .minZ = 1, .maxX = 29, .maxZ = 27, .floor = 0, .height = houseHeight };
	constexpr Space cellar = { .minX = 13, .minZ = 1, .maxX = 41, .maxZ = 27, .floor = cellarFloor, .height = cellarHeight };

	constexpr std::array<Space, 12> spaces = { {
		largeRoom,
		{ .minX = 30, .minZ = 1, .maxX = 41, .maxZ = 12, .floor = 0, .height = houseHeight },
		{ .minX = 30, .minZ = 13, .maxX = 41, .maxZ = 27, .floor = 0, .height = houseHeight },
		cellar,
		{ .minX = 1, .minZ = 1, .maxX = 12, .maxZ = 13, .floor = cellarFloor, .height = cellarHeight },

		// The way in, the doors to the small rooms and the corridor
		{ .minX = 0, .minZ = 9, .maxX = 1, .maxZ = 15, .floor = 0, .height = 9 },
		{ .minX = 29, .minZ = 3, .maxX = 30, .maxZ = 9, .floor = 0, .height = 9 },
		{ .minX = 29, .minZ = 14, .maxX = 30, .maxZ = 20, .floor = 0, .height = 9 },
		{ .minX = 2, .minZ = 27, .maxX = 8, .maxZ = 28, .floor = 0, .height = 9 },

		// From the foot of the stair to the cellar, on to the store room, and out to the tunnel
		{ .minX = 34, .minZ = 27, .maxX = 41, .maxZ = 28, .floor = cellarFloor, .height = 9 },
		{ .minX = 12, .minZ = 4, .maxX = 13, .maxZ = 10, .floor = cellarFloor, .height = 9 },
		{ .minX = 41, .minZ = 10, .maxX = 43, .maxZ = 16, .floor = cellarFloor, .height = 9 },
	} };

	// The corridor runs the length of the house, and most of it is a stair that goes down two blocks in every three
	constexpr Space corridor = { .minX = 1, .minZ = 28, .maxX = 41, .maxZ = 36, .floor = cellarFloor, .height = houseHeight - cellarFloor };
	constexpr int stairTop = 9;

	struct Point
	{
		float x = 0.0f;
		float z = 0.0f;
	};

	constexpr std::array<Point, 4> tunnel = { { { 41.0f, 13.0f }, { 56.0f, 13.0f }, { 60.0f, 30.0f }, { 54.0f, 52.0f } } };
	constexpr Point cave = { 50.0f, 58.0f };
	constexpr float caveRadius = 13.0f;

	struct Types
	{
		world::BlockType stone = world::airBlock;
		world::BlockType brick = world::airBlock;
		world::BlockType timber = world::airBlock;
		world::BlockType planks = world::airBlock;
		world::BlockType plaster = world::airBlock;
		world::BlockType window = world::airBlock;
		world::BlockType path = world::airBlock;
		world::BlockType gravel = world::airBlock;
		world::BlockType crate = world::airBlock;
		world::BlockType lantern = world::airBlock;
		world::BlockType shelf = world::airBlock;
	};

	Types types;

	// Nothing means whatever is there stays
	using Block = std::optional<world::BlockEntry>;

	constexpr world::BlockEntry open = world::MakeBlock(world::airBlock);

	int StairFloor(int in_x)
	{
		return in_x < stairTop ? 0 : std::max(-((in_x - stairTop + 1) * 2 + 2) / 3, cellarFloor);
	}

	// How far from the middle of the tunnel or the cave a place is, with their walls at 1
	float CaveAt(int in_x, int in_z)
	{
		const float x = static_cast<float>(in_x) + 0.5f;
		const float z = static_cast<float>(in_z) + 0.5f;
		const float roughness = 0.5f + 0.5f * std::sin(x * 0.55f) * std::cos(z * 0.45f);

		float nearest = std::hypot(x - cave.x, z - cave.z) / (caveRadius + roughness);

		for (size_t index = 0; index + 1 < tunnel.size(); ++index)
		{
			const Point& from = tunnel[index];
			const float alongX = tunnel[index + 1].x - from.x;
			const float alongZ = tunnel[index + 1].z - from.z;
			const float along = std::clamp(((x - from.x) * alongX + (z - from.z) * alongZ) / (alongX * alongX + alongZ * alongZ), 0.0f, 1.0f);

			nearest = std::min(nearest, std::hypot(x - from.x - alongX * along, z - from.z - alongZ * along) / (4.5f + roughness));
		}

		return nearest;
	}

	// What stands in the rooms
	Block FurnitureAt(int in_x, int in_y, int in_z)
	{
		const bool isPillarZ = in_z == 8 || in_z == 9 || in_z == 18 || in_z == 19;

		if (largeRoom.Holds(in_x, in_y, in_z, 0))
		{
			if ((in_x == 9 || in_x == 10 || in_x == 20 || in_x == 21) && isPillarZ)
			{
				return world::MakeBlock(types.timber);
			}

			// Shelves along the northern wall, and a table
			if (in_z == 1 && in_x >= 12 && in_x < 19 && in_y < 7)
			{
				return world::MakeBlock(types.shelf, 2);
			}

			if (in_x >= 13 && in_x < 18 && in_z >= 12 && in_z < 15 && in_y < 3)
			{
				return world::MakeBlock(types.planks);
			}
		}

		if (cellar.Holds(in_x, in_y, in_z, 0) && (in_x == 21 || in_x == 22 || in_x == 32 || in_x == 33) && isPillarZ)
		{
			return world::MakeBlock(types.brick);
		}

		// Crates in the corner of the second small room and of the store room
		if ((in_x >= 38 && in_x < 41 && in_z >= 13 && in_z < 16 && in_y >= 0 && in_y < 3) || (in_x >= 1 && in_x < 4 && in_z >= 1 && in_z < 5 && in_y >= cellarFloor && in_y < cellarFloor + 4))
		{
			return world::MakeBlock(types.crate);
		}

		return open;
	}

	Block BlockAt(int in_x, int in_y, int in_z, float in_cave)
	{
		if (corridor.Holds(in_x, in_y, in_z, 0))
		{
			return in_y >= StairFloor(in_x) ? open : world::MakeBlock(types.stone);
		}

		for (const Space& space : spaces)
		{
			if (space.Holds(in_x, in_y, in_z, 0))
			{
				return FurnitureAt(in_x, in_y, in_z);
			}
		}

		// The house itself, with a flat roof and a low wall round it
		if (in_x >= 0 && in_x < width && in_z >= 0 && in_z < depth && in_y >= -1)
		{
			const bool isOuter = in_x == 0 || in_z == 0 || in_x == width - 1 || in_z == depth - 1;

			if (in_y == -1 || in_y == houseHeight)
			{
				return world::MakeBlock(types.planks);
			}

			if (in_y > houseHeight)
			{
				return isOuter && in_y == houseHeight + 1 ? Block(world::MakeBlock(types.stone)) : std::nullopt;
			}

			const int along = in_z == 0 || in_z == depth - 1 ? in_x : in_z;
			const bool isWindow = isOuter && in_y >= 4 && in_y < 8 && along % 8 >= 3 && along % 8 < 6;

			return world::MakeBlock(isWindow ? types.window : (along % 8 == 0 ? types.timber : types.plaster));
		}

		// Dug out of the ground, lower towards its walls
		if (in_cave < 1.0f && in_y >= cellarFloor && in_y < cellarFloor + 7 + static_cast<int>(4.0f * std::sqrt(1.0f - in_cave * in_cave)))
		{
			return open;
		}

		if (in_cave < 1.0f && in_y == cellarFloor - 1)
		{
			return world::MakeBlock(types.gravel);
		}

		for (const Space& space : spaces)
		{
			if (space.floor < 0 && space.Holds(in_x, in_y, in_z, 1))
			{
				return world::MakeBlock(in_y < space.floor ? types.path : types.stone);
			}
		}

		return corridor.Holds(in_x, in_y, in_z, 1) && in_y < 0 ? Block(world::MakeBlock(types.stone)) : std::nullopt;
	}
}

void testhouse::Initialize()
{
	types.stone = world::FindBlockType("base:stone");
	types.brick = world::FindBlockType("base:brick");
	types.timber = world::FindBlockType("base:timber");
	types.planks = world::FindBlockType("base:planks");
	types.plaster = world::FindBlockType("base:plaster");
	types.window = world::FindBlockType("base:window");
	types.path = world::FindBlockType("base:path");
	types.gravel = world::FindBlockType("base:gravel");
	types.crate = world::FindBlockType("base:crate");
	types.lantern = world::FindBlockType("base:lantern");
	types.shelf = world::FindBlockType("base:shelf");
}

void testhouse::Place(const world::ChunkCoord& in_chunk, std::span<world::BlockEntry> inout_blocks)
{
	constexpr int64_t size = world::chunkBlocks;

	// Compared as whole chunks, so everything after this can be ordinary integers
	if (in_chunk.x * size >= cornerX + maxX || (in_chunk.x + 1) * size <= cornerX + minX || in_chunk.y * size >= maxY || (in_chunk.y + 1) * size <= minY || in_chunk.z * size >= cornerZ + maxZ || (in_chunk.z + 1) * size <= cornerZ + minZ)
	{
		return;
	}

	for (int localZ = 0; localZ < size; ++localZ)
	{
		for (int localX = 0; localX < size; ++localX)
		{
			const int x = static_cast<int>(in_chunk.x * size) + localX - cornerX;
			const int z = static_cast<int>(in_chunk.z * size) + localZ - cornerZ;

			if (x < minX || x >= maxX || z < minZ || z >= maxZ)
			{
				continue;
			}

			const float fromCave = CaveAt(x, z);

			for (int localY = 0; localY < size; ++localY)
			{
				const int y = static_cast<int>(in_chunk.y * size) + localY;

				if (y < minY || y >= maxY)
				{
					continue;
				}

				Block block = BlockAt(x, y, z, fromCave);

				// A lantern either side of the way in
				if (x == -1 && (z == 8 || z == 15) && y == 6)
				{
					block = world::MakeBlock(types.lantern);
				}

				if (block)
				{
					inout_blocks[static_cast<size_t>(world::ChunkBlockIndex(localX, localY, localZ))] = *block;
				}
			}
		}
	}
}
