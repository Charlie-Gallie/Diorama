#include "Underground.hpp"

#include "Hash.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

using namespace solar;

namespace
{
	// Measured in blocks throughout, four to the metre. The ground above ends at 0
	constexpr int cellarFloor = -28;
	constexpr int cavernFloor = -60;

	// A walled space, up to but not including its far corner
	struct Room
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
	};

	constexpr Room hall = { .minX = -52, .minZ = -14, .maxX = -16, .maxZ = 20, .floor = cellarFloor, .height = 13 };
	constexpr Room store = { .minX = -74, .minZ = -8, .maxX = -55, .maxZ = 12, .floor = cellarFloor, .height = 11 };

	// Through the three blocks of wall between the two
	constexpr Room doorway = { .minX = -55, .minZ = -1, .maxX = -52, .maxZ = 5, .floor = cellarFloor, .height = 9 };

	// The stair goes down one block for every two along, from its top at the southern end into the hall
	constexpr int stairMinX = -38;
	constexpr int stairMaxX = -30;
	constexpr int stairBottom = hall.maxZ;
	constexpr int stairTop = stairBottom - cellarFloor * 2;
	constexpr int stairHeadroom = 12;

	// Where it comes this close to the surface the stair is open to the sky
	constexpr int thinnestRoof = 3;

	// A passage is a line of these, with its floor running evenly from one to the next. Every bend is on the
	// level, so the floors of the two stretches meet without a step
	struct Stop
	{
		float x = 0.0f;
		float z = 0.0f;
		float floor = 0.0f;
	};

	constexpr std::array<Stop, 5> wayDown = { {
		{ -18.0f, 2.0f, cellarFloor },
		{ -4.0f, 2.0f, cellarFloor },
		{ 58.0f, 28.0f, cavernFloor },
		{ 64.0f, 44.0f, cavernFloor },
		{ 54.0f, 66.0f, cavernFloor },
	} };

	constexpr std::array<Stop, 6> wayUp = { {
		{ 10.0f, 84.0f, cavernFloor },
		{ -10.0f, 84.0f, cavernFloor },
		{ -78.0f, 84.0f, cellarFloor },
		{ -90.0f, 72.0f, cellarFloor },
		{ -66.0f, 24.0f, cellarFloor },
		{ -66.0f, 10.0f, cellarFloor },
	} };

	constexpr float passageHalfWidth = 5.0f;
	constexpr float passageHeight = 12.0f;

	constexpr float cavernX = 40.0f;
	constexpr float cavernZ = 84.0f;
	constexpr float cavernHalfX = 40.0f;
	constexpr float cavernHalfZ = 30.0f;
	constexpr float cavernHeight = 30.0f;

	struct Pillar
	{
		float x = 0.0f;
		float z = 0.0f;
		float radius = 0.0f;
	};

	constexpr std::array<Pillar, 5> pillars = { {
		{ 30.0f, 74.0f, 3.5f },
		{ 48.0f, 92.0f, 4.5f },
		{ 22.0f, 96.0f, 2.5f },
		{ 62.0f, 82.0f, 3.0f },
		{ 40.0f, 104.0f, 3.0f },
	} };

	// Everything dug out lies inside this
	constexpr int minX = -104;
	constexpr int maxX = 90;
	constexpr int minY = -64;
	constexpr int maxY = 5;
	constexpr int minZ = -20;
	constexpr int maxZ = 124;

	struct Types
	{
		world::BlockType stone = world::airBlock;
		world::BlockType brick = world::airBlock;
		world::BlockType timber = world::airBlock;
		world::BlockType planks = world::airBlock;
		world::BlockType path = world::airBlock;
		world::BlockType gravel = world::airBlock;
		world::BlockType rockMoss = world::airBlock;
		world::BlockType rockDark = world::airBlock;
		world::BlockType crate = world::airBlock;
		world::BlockType lantern = world::airBlock;
		world::BlockType shelf = world::airBlock;
	};

	Types types;

	// Nothing means the terrain stays as it is
	using Placed = std::optional<world::BlockEntry>;

	uint64_t HashOf(int in_x, int in_y, int in_z, uint64_t in_seed)
	{
		return Hash(in_x, in_y, in_z, in_seed + 0x0C4Eull);
	}

	// Turned some way that comes from where it is, for blocks that are not by themselves
	Placed MakeTurned(world::BlockType in_type, int in_x, int in_y, int in_z, uint64_t in_seed)
	{
		return world::MakeBlock(in_type, static_cast<uint32_t>(HashOf(in_x, in_y, in_z, in_seed) >> 62));
	}

	// Smooth noise with a value every in_spacing blocks, from -1 to 1
	float Noise(int in_x, int in_z, int in_spacing, uint64_t in_seed)
	{
		const float x = static_cast<float>(in_x) / static_cast<float>(in_spacing);
		const float z = static_cast<float>(in_z) / static_cast<float>(in_spacing);
		const int cellX = static_cast<int>(std::floor(x));
		const int cellZ = static_cast<int>(std::floor(z));

		const auto fade = [](float in_t)
		{
			return in_t * in_t * (3.0f - 2.0f * in_t);
		};
		const auto corner = [&](int in_offsetX, int in_offsetZ)
		{
			return static_cast<float>(HashOf(cellX + in_offsetX, in_spacing, cellZ + in_offsetZ, in_seed) >> 48) / 32767.5f - 1.0f;
		};

		const float u = fade(x - static_cast<float>(cellX));
		const float v = fade(z - static_cast<float>(cellZ));
		const float near = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * u;
		const float far = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * u;

		return near + (far - near) * v;
	}

	// The air dug out of one column by one part of the caves, from floor up to but not including top
	struct Gap
	{
		int floor = 0;
		int top = 0;

		bool Holds(int in_y) const { return in_y >= floor && in_y < top; }
		bool IsEmpty() const { return top <= floor; }
	};

	template <size_t Count>
	Gap PassageAt(const std::array<Stop, Count>& in_stops, int in_x, int in_z, uint64_t in_seed)
	{
		const float x = static_cast<float>(in_x) + 0.5f;
		const float z = static_cast<float>(in_z) + 0.5f;

		float nearest = 1000.0f;
		float floor = 0.0f;

		for (size_t index = 0; index + 1 < in_stops.size(); ++index)
		{
			const Stop& from = in_stops[index];
			const Stop& to = in_stops[index + 1];
			const float alongX = to.x - from.x;
			const float alongZ = to.z - from.z;
			const float along = std::clamp(((x - from.x) * alongX + (z - from.z) * alongZ) / (alongX * alongX + alongZ * alongZ), 0.0f, 1.0f);
			const float distance = std::hypot(x - from.x - alongX * along, z - from.z - alongZ * along);

			if (distance < nearest)
			{
				nearest = distance;
				floor = from.floor + (to.floor - from.floor) * along;
			}
		}

		const float across = nearest / (passageHalfWidth + Noise(in_x, in_z, 7, in_seed) * 1.5f);

		if (across >= 1.0f)
		{
			return {};
		}

		// Walls that stand upright as far as the shoulders, then an arch
		const float arch = passageHeight * (0.6f + 0.4f * std::sqrt(1.0f - across * across)) + Noise(in_x, in_z, 5, in_seed + 1);
		const int bottom = static_cast<int>(std::floor(floor + 0.5f));

		return { bottom, bottom + static_cast<int>(arch) };
	}

	Gap CavernAt(int in_x, int in_z, uint64_t in_seed)
	{
		const float x = static_cast<float>(in_x) + 0.5f;
		const float z = static_cast<float>(in_z) + 0.5f;
		const float out = std::hypot((x - cavernX) / cavernHalfX, (z - cavernZ) / cavernHalfZ) + Noise(in_x, in_z, 11, in_seed + 2) * 0.12f;

		if (out >= 1.0f)
		{
			return {};
		}

		for (const Pillar& pillar : pillars)
		{
			if (std::hypot(x - pillar.x, z - pillar.z) < pillar.radius + Noise(in_x, in_z, 4, in_seed + 3) * 0.8f)
			{
				return {};
			}
		}

		// A mound at the northern side, rising slowly enough to walk up a block at a time
		const float mound = std::clamp((14.0f - std::hypot(x - 30.0f, z - 62.0f)) * 0.5f, 0.0f, 5.0f);
		const float roof = cavernHeight * std::sqrt(1.0f - out * out * 0.85f) + Noise(in_x, in_z, 6, in_seed + 4) * 2.0f;

		return { cavernFloor + static_cast<int>(mound), cavernFloor + static_cast<int>(roof) };
	}

	int StairFloor(int in_z)
	{
		return cellarFloor + (in_z - stairBottom + 1) / 2;
	}

	// How far from the edge of the room something stands, with the wall itself at 0
	int FromWall(const Room& in_room, int in_x, int in_z)
	{
		return std::min({ in_x - in_room.minX, in_room.maxX - 1 - in_x, in_z - in_room.minZ, in_room.maxZ - 1 - in_z });
	}

	// What stands in the hall and the store room, air included
	Placed InsideAt(int in_x, int in_y, int in_z, uint64_t in_seed)
	{
		const int up = in_y - cellarFloor;
		const world::BlockEntry air = world::MakeBlock(world::airBlock);

		if (hall.Holds(in_x, in_z))
		{
			// Two rows of three pillars, with a beam along the top of each row
			const int x = in_x - hall.minX;
			const int z = in_z - hall.minZ;
			const bool isRow = x == 10 || x == 11 || x == 24 || x == 25;
			const bool isPillar = isRow && (z == 7 || z == 8 || z == 16 || z == 17 || z == 25 || z == 26);

			if (isPillar)
			{
				return up == 0 || up >= hall.height - 2 ? Placed(world::MakeBlock(types.stone)) : MakeTurned(types.brick, in_x, in_y, in_z, in_seed);
			}

			if (isRow && up == hall.height - 1)
			{
				return world::MakeBlock(types.timber);
			}

			// A lantern on the wall side of every pillar
			if ((x == 9 || x == 26) && (z == 7 || z == 16 || z == 25) && up == 7)
			{
				return world::MakeBlock(types.lantern);
			}

			return air;
		}

		// Crates stacked in the corners and shelves along the northern wall, clear of both ways in
		if (store.Holds(in_x, in_z))
		{
			const int x = in_x - store.minX;
			const int z = in_z - store.minZ;

			if (z == 0 && x >= 2 && x < 17 && up < 7)
			{
				return world::MakeBlock(types.shelf);
			}

			if (x < 5 && z > 3 && FromWall(store, in_x, in_z) < 2 && up < static_cast<int>(HashOf(in_x / 2, 0, in_z / 2, in_seed) % 4))
			{
				return world::MakeBlock(types.crate);
			}

			return air;
		}

		return air;
	}

	// The wall around the open end of the stair, with its gap at the top of the steps
	bool IsKerb(int in_x, int in_z)
	{
		const bool isAround = in_x >= stairMinX - 1 && in_x < stairMaxX + 1 && in_z < stairTop + 2;
		const bool isOver = in_x >= stairMinX && in_x < stairMaxX;

		// The stair is open to the sky from here up
		const int openFrom = stairBottom - 1 + (-thinnestRoof - stairHeadroom - cellarFloor) * 2;

		return isAround && in_z >= openFrom - 1 && (isOver == false || in_z == openFrom - 1);
	}

	// From the street to the top of the stair, over ground the village keeps level
	bool IsPath(int in_x, int in_z)
	{
		return (in_x >= -26 && in_x < -21 && in_z >= -16 && in_z < stairTop + 7) || (in_x >= stairMinX && in_x < -21 && in_z >= stairTop && in_z < stairTop + 7);
	}
}

void underground::Initialize()
{
	types.stone = world::FindBlockType("base:stone");
	types.brick = world::FindBlockType("base:brick");
	types.timber = world::FindBlockType("base:timber");
	types.planks = world::FindBlockType("base:planks");
	types.path = world::FindBlockType("base:path");
	types.gravel = world::FindBlockType("base:gravel");
	types.rockMoss = world::FindBlockType("base:rock_moss");
	types.rockDark = world::FindBlockType("base:rock_dark");
	types.crate = world::FindBlockType("base:crate");
	types.lantern = world::FindBlockType("base:lantern");
	types.shelf = world::FindBlockType("base:shelf");
}

void underground::Place(const world::ChunkCoord& in_chunk, uint64_t in_seed, std::span<world::BlockEntry> inout_blocks)
{
	constexpr int64_t size = world::chunkBlocks;

	// Compared as whole chunks, so everything after this can be ordinary integers
	if (in_chunk.x * size >= maxX || (in_chunk.x + 1) * size <= minX || in_chunk.y * size >= maxY || (in_chunk.y + 1) * size <= minY || in_chunk.z * size >= maxZ || (in_chunk.z + 1) * size <= minZ)
	{
		return;
	}

	const int fromX = static_cast<int>(in_chunk.x * size);
	const int fromY = static_cast<int>(in_chunk.y * size);
	const int fromZ = static_cast<int>(in_chunk.z * size);

	const world::BlockEntry air = world::MakeBlock(world::airBlock);

	for (int localZ = 0; localZ < size; ++localZ)
	{
		for (int localX = 0; localX < size; ++localX)
		{
			const int x = fromX + localX;
			const int z = fromZ + localZ;

			const std::array<Gap, 3> gaps = { PassageAt(wayDown, x, z, in_seed), PassageAt(wayUp, x, z, in_seed), CavernAt(x, z, in_seed) };
			const bool isCavern = gaps[2].IsEmpty() == false;

			// The rooms with their walls, and the stair with its own
			const Room* room = nullptr;

			for (const Room* const candidate : { &doorway, &hall, &store })
			{
				if (candidate->Holds(x, z))
				{
					room = candidate;
					break;
				}
			}

			const bool isRoomWall = room == nullptr && (hall.Holds(x, z, 1) || store.Holds(x, z, 1) || doorway.Holds(x, z, 1));
			const bool isStair = z >= stairBottom && z < stairTop && x >= stairMinX - 1 && x < stairMaxX + 1;
			const bool isStairWall = isStair && (x < stairMinX || x >= stairMaxX);
			const int stairFloor = StairFloor(z);
			const int stairCeiling = stairFloor + stairHeadroom >= -thinnestRoof ? maxY : stairFloor + stairHeadroom;

			const bool isKerb = IsKerb(x, z);
			const bool isPath = IsPath(x, z);

			for (int localY = 0; localY < size; ++localY)
			{
				const int y = fromY + localY;
				Placed placed;

				// What was built comes first, then the caves broke through its walls
				if (room != nullptr && y >= room->floor && y < room->floor + room->height)
				{
					placed = room == &doorway ? Placed(air) : InsideAt(x, y, z, in_seed);
				}
				else if (isStair && isStairWall == false && y >= stairFloor && y < stairCeiling)
				{
					placed = air;
				}
				else if (std::any_of(gaps.begin(), gaps.end(), [y](const Gap& in_gap)
				{
					return in_gap.Holds(y);
				}))
				{
					placed = air;
				}
				else if (room != nullptr && (y == room->floor - 1 || y == room->floor + room->height))
				{
					placed = room == &store ? MakeTurned(types.planks, x, y, z, in_seed) : world::MakeBlock(y < room->floor ? types.path : types.stone);
				}
				else if (isRoomWall && y >= cellarFloor - 1 && y <= cellarFloor + hall.height)
				{
					placed = world::MakeBlock(types.stone);
				}
				else if (isStair && y >= stairFloor - 2 && y <= stairCeiling && y < 0)
				{
					placed = world::MakeBlock(types.stone);
				}
				else if (isKerb && y >= -1 && y < 4)
				{
					placed = world::MakeBlock(types.stone);
				}
				else if (isPath && y == -1)
				{
					placed = world::MakeBlock(types.path);
				}
				else if (std::any_of(gaps.begin(), gaps.end(), [y](const Gap& in_gap)
				{
					return in_gap.IsEmpty() == false && y == in_gap.floor - 1;
				}))
				{
					// Loose stones underfoot, with moss in the damp of the cavern
					const float patch = Noise(x, z, 9, in_seed + 5);
					placed = world::MakeBlock(patch > 0.25f ? types.gravel : (isCavern && patch < -0.15f ? types.rockMoss : types.rockDark));
				}

				// Lanterns either side of the top of the stair
				if (y == 4 && z == stairTop + 1 && (x == stairMinX - 1 || x == stairMaxX))
				{
					placed = world::MakeBlock(types.lantern);
				}

				if (placed)
				{
					inout_blocks[static_cast<size_t>(world::ChunkBlockIndex(localX, localY, localZ))] = *placed;
				}
			}
		}
	}
}
