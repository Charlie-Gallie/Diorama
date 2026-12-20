#include "solar/Module.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

using namespace solar;

namespace
{
	world::BlockType grass = world::airBlock;
	world::BlockType dirt = world::airBlock;
	world::BlockType rock = world::airBlock;

	// One chunk, filled here and handed to the engine. A global rather than a local, because 128 KB
	// would overflow a module's stack
	std::array<world::BlockEntry, world::chunkBlockCount> blocks;

	// Integers in, integers out, so the same block gets the same answer however far it is from the
	// origin. Float noise fed absolute positions is what breaks down far out
	uint64_t Hash(int64_t in_x, int64_t in_y, int64_t in_z, uint64_t in_seed)
	{
		uint64_t hash = in_seed;
		hash ^= static_cast<uint64_t>(in_x) * 0x9E3779B97F4A7C15ull;
		hash ^= static_cast<uint64_t>(in_y) * 0xC2B2AE3D27D4EB4Full;
		hash ^= static_cast<uint64_t>(in_z) * 0x165667B19E3779F9ull;

		hash ^= hash >> 31;
		hash *= 0xBF58476D1CE4E5B9ull;
		hash ^= hash >> 29;
		hash *= 0x94D049BB133111EBull;
		hash ^= hash >> 32;

		return hash;
	}

	// Rounds towards negative infinity, so -1 is in cell -1 rather than cell 0
	int64_t FloorDivide(int64_t in_value, int64_t in_divisor)
	{
		const int64_t quotient = in_value / in_divisor;

		return (in_value % in_divisor != 0 && in_value < 0) ? quotient - 1 : quotient;
	}

	// A random value from 0 to 1 at every in_spacing blocks, blended smoothly in between. Only the
	// position inside a cell becomes a float, and that is small wherever the cell is
	float ValueNoise(int64_t in_x, int64_t in_z, int64_t in_spacing, uint64_t in_seed)
	{
		const int64_t cellX = FloorDivide(in_x, in_spacing);
		const int64_t cellZ = FloorDivide(in_z, in_spacing);

		const float fractionX = static_cast<float>(in_x - cellX * in_spacing) / static_cast<float>(in_spacing);
		const float fractionZ = static_cast<float>(in_z - cellZ * in_spacing) / static_cast<float>(in_spacing);

		auto corner = [&](int64_t in_cellX, int64_t in_cellZ)
		{
			return static_cast<float>(Hash(in_cellX, 0, in_cellZ, in_seed) >> 40) / static_cast<float>(1ull << 24);
		};

		auto smooth = [](float in_t)
		{
			return in_t * in_t * (3.0f - 2.0f * in_t);
		};

		const float blendX = smooth(fractionX);
		const float lowerRow = corner(cellX, cellZ) + (corner(cellX + 1, cellZ) - corner(cellX, cellZ)) * blendX;
		const float upperRow = corner(cellX, cellZ + 1) + (corner(cellX + 1, cellZ + 1) - corner(cellX, cellZ + 1)) * blendX;

		return lowerRow + (upperRow - lowerRow) * smooth(fractionZ);
	}

	// The height of the top block in a column. Broad hills with smaller bumps on top, flattened
	// around the origin where the debug client stands its props on the ground
	int64_t GroundHeight(int64_t in_x, int64_t in_z, uint64_t in_seed)
	{
		const float hills = ValueNoise(in_x, in_z, 64, in_seed) * 28.0f - 10.0f;
		const float bumps = ValueNoise(in_x, in_z, 8, in_seed + 1) * 3.0f;

		const float distance = static_cast<float>(std::max(in_x < 0 ? -in_x : in_x, in_z < 0 ? -in_z : in_z));
		const float wildness = std::clamp((distance - 16.0f) / 24.0f, 0.0f, 1.0f);

		return -1 + static_cast<int64_t>((hills + bumps) * wildness);
	}
}

void OnInit()
{
	grass = world::FindBlockType("base:grass");
	dirt = world::FindBlockType("base:dirt");
	rock = world::FindBlockType("base:rock");
}

void OnGenerateChunk(int64_t in_x, int64_t in_y, int64_t in_z)
{
	const uint64_t seed = world::GetSeed();

	for (int z = 0; z < world::chunkBlocks; ++z)
	{
		for (int x = 0; x < world::chunkBlocks; ++x)
		{
			// Worked out once per column rather than for every block in it
			const int64_t worldX = in_x * world::chunkBlocks + x;
			const int64_t worldZ = in_z * world::chunkBlocks + z;
			const int64_t ground = GroundHeight(worldX, worldZ, seed);

			for (int y = 0; y < world::chunkBlocks; ++y)
			{
				const int64_t worldY = in_y * world::chunkBlocks + y;
				const int64_t depth = ground - worldY;

				world::BlockType type = world::airBlock;

				if (depth == 0)
				{
					// High ground is bare
					type = ground >= 10 ? rock : grass;
				}
				else if (depth > 0)
				{
					type = depth <= 3 ? dirt : rock;
				}

				// A quarter turn from the position, so a field of one block type does not line up
				const uint32_t turn = static_cast<uint32_t>(Hash(worldX, worldY, worldZ, seed) >> 62);

				blocks[world::ChunkBlockIndex(x, y, z)] = world::MakeBlock(type, turn);
			}
		}
	}

	world::SetChunk({ in_x, in_y, in_z }, blocks);
}
