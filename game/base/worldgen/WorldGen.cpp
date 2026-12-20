#include "solar/Module.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

using namespace solar;

// The terrain only: its shape and what it is made of. Anything standing on it - plants, trees, paths,
// buildings - is placed by later passes as blocks of its own, so none of it is decided here
namespace
{
	world::BlockType grass = world::airBlock;
	world::BlockType dirt = world::airBlock;
	world::BlockType rock = world::airBlock;

	constexpr int blocksPerMetre = world::voxelsPerMetre / world::blockVoxels;

	// Blocks of earth under the grass before rock begins
	constexpr int64_t soilDepth = 4;

	// A drop this many blocks or more beside a column is a cliff, so its top shows rock rather than grass
	constexpr int64_t cliffDrop = 3;

	// One chunk, filled here and handed to the engine. A global rather than a local, because 128 KB
	// would overflow a module's stack
	std::array<world::BlockEntry, world::chunkBlockCount> blocks;

	// --- Noise. Integers in, so the same place gets the same answer however far it is from the origin.
	// Only the position inside a lattice cell is ever a float, and that is small wherever the cell is ---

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

	// A place as a whole number of blocks plus a small offset, which is how a warped position stays
	// exact far from the origin
	struct Point
	{
		int64_t x = 0;
		int64_t z = 0;
		float offsetX = 0.0f;
		float offsetZ = 0.0f;
	};

	// Sixteen directions round the circle, so a lattice point picks a gradient without any trigonometry
	constexpr std::array<std::array<float, 2>, 16> gradients = { {
		{ 1.0f, 0.0f }, { 0.924f, 0.383f }, { 0.707f, 0.707f }, { 0.383f, 0.924f },
		{ 0.0f, 1.0f }, { -0.383f, 0.924f }, { -0.707f, 0.707f }, { -0.924f, 0.383f },
		{ -1.0f, 0.0f }, { -0.924f, -0.383f }, { -0.707f, -0.707f }, { -0.383f, -0.924f },
		{ 0.0f, -1.0f }, { 0.383f, -0.924f }, { 0.707f, -0.707f }, { 0.924f, -0.383f },
	} };

	// Gradient noise with a lattice point every in_spacing blocks, roughly -0.7 to 0.7
	float Perlin(const Point& in_point, int64_t in_spacing, uint64_t in_seed)
	{
		int64_t cellX = FloorDivide(in_point.x, in_spacing);
		int64_t cellZ = FloorDivide(in_point.z, in_spacing);

		float fractionX = (static_cast<float>(in_point.x - cellX * in_spacing) + in_point.offsetX) / static_cast<float>(in_spacing);
		float fractionZ = (static_cast<float>(in_point.z - cellZ * in_spacing) + in_point.offsetZ) / static_cast<float>(in_spacing);

		// An offset can carry the point into a neighbouring cell
		const float wholeX = std::floor(fractionX);
		const float wholeZ = std::floor(fractionZ);
		cellX += static_cast<int64_t>(wholeX);
		cellZ += static_cast<int64_t>(wholeZ);
		fractionX -= wholeX;
		fractionZ -= wholeZ;

		auto corner = [&](int64_t in_offsetX, int64_t in_offsetZ)
		{
			const auto& gradient = gradients[Hash(cellX + in_offsetX, 0, cellZ + in_offsetZ, in_seed) >> 60];

			return gradient[0] * (fractionX - static_cast<float>(in_offsetX)) + gradient[1] * (fractionZ - static_cast<float>(in_offsetZ));
		};

		auto fade = [](float in_t)
		{
			return in_t * in_t * in_t * (in_t * (in_t * 6.0f - 15.0f) + 10.0f);
		};

		const float u = fade(fractionX);
		const float v = fade(fractionZ);

		const float near = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * u;
		const float far = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * u;

		return near + (far - near) * v;
	}

	// Octaves at half the spacing and half the strength each, stopping before the spacing gets too fine
	// to mean anything
	float Fractal(const Point& in_point, int64_t in_spacing, int in_octaves, uint64_t in_seed)
	{
		float total = 0.0f;
		float amplitude = 1.0f;
		int64_t spacing = in_spacing;

		for (int octave = 0; octave < in_octaves && spacing >= 2; ++octave)
		{
			total += Perlin(in_point, spacing, in_seed + static_cast<uint64_t>(octave) * 0x51ull) * amplitude;
			amplitude *= 0.5f;
			spacing /= 2;
		}

		return total;
	}

	float SmoothStep(float in_from, float in_to, float in_value)
	{
		const float t = std::clamp((in_value - in_from) / (in_to - in_from), 0.0f, 1.0f);

		return t * t * (3.0f - 2.0f * t);
	}

	constexpr int64_t Blocks(float in_metres)
	{
		return static_cast<int64_t>(in_metres * blocksPerMetre);
	}

	struct Column
	{
		// Blocks below this are solid, so the surface is at this many blocks
		int64_t top = 0;
		bool rocky = false;
	};

	Column Shape(int64_t in_x, int64_t in_z, uint64_t in_seed)
	{
		const Point point = { in_x, in_z };

		// Warped, so hills wander rather than following the lattice
		const float warpX = Fractal(point, Blocks(28.0f), 3, in_seed + 1) * static_cast<float>(Blocks(6.0f));
		const float warpZ = Fractal(point, Blocks(28.0f), 3, in_seed + 2) * static_cast<float>(Blocks(6.0f));
		const Point warped = { in_x, in_z, warpX, warpZ };

		// Broad, low rolls with gentle hills on them, in metres
		const float rolls = Perlin(point, Blocks(160.0f), in_seed + 3);
		const float hills = Fractal(warped, Blocks(40.0f), 3, in_seed + 4);

		float height = rolls * 4.5f + hills * 1.6f;

		// Rare outcrops of rock, ridged so they break into faces rather than swelling like the hills
		const float outcrop = SmoothStep(0.32f, 0.45f, Perlin(point, Blocks(60.0f), in_seed + 6));

		if (outcrop > 0.0f)
		{
			const float ridged = 1.0f - std::abs(Fractal(warped, Blocks(4.0f), 3, in_seed + 7));
			height += outcrop * (ridged * ridged * 1.6f + 0.3f);
		}

		// Flat where the debug client stands its props and the player starts
		const float distance = static_cast<float>(std::max(std::abs(in_x), std::abs(in_z))) / blocksPerMetre;
		const float wildness = SmoothStep(10.0f, 30.0f, distance);

		return {
			.top = static_cast<int64_t>(std::floor(height * wildness * blocksPerMetre + 0.5f)),
			.rocky = outcrop * wildness > 0.5f,
		};
	}

	// The columns of one chunk and a ring of their neighbours, so a column can see how far the ground
	// falls away beside it. Kept between calls, since the engine asks for a whole stack of chunks at
	// one x and z before moving on
	constexpr int columnsSide = world::chunkBlocks + 2;
	std::array<Column, columnsSide * columnsSide> columns;
	bool haveColumns = false;
	int64_t columnsX = 0;
	int64_t columnsZ = 0;

	const Column& ColumnAt(int in_x, int in_z)
	{
		return columns[static_cast<size_t>((in_z + 1) * columnsSide + in_x + 1)];
	}

	void ShapeColumns(int64_t in_chunkX, int64_t in_chunkZ, uint64_t in_seed)
	{
		if (haveColumns && columnsX == in_chunkX && columnsZ == in_chunkZ)
		{
			return;
		}

		for (int z = -1; z <= world::chunkBlocks; ++z)
		{
			for (int x = -1; x <= world::chunkBlocks; ++x)
			{
				columns[static_cast<size_t>((z + 1) * columnsSide + x + 1)] = Shape(in_chunkX * world::chunkBlocks + x, in_chunkZ * world::chunkBlocks + z, in_seed);
			}
		}

		haveColumns = true;
		columnsX = in_chunkX;
		columnsZ = in_chunkZ;
	}
}

void OnInit()
{
	grass = world::FindBlockType("base:grass");
	dirt = world::FindBlockType("base:dirt");
	rock = world::FindBlockType("base:rock");

	// A rebuilt generator may come with a new seed or new rules
	haveColumns = false;
}

void OnGenerateChunk(int64_t in_x, int64_t in_y, int64_t in_z)
{
	const uint64_t seed = world::GetSeed();

	ShapeColumns(in_x, in_z, seed);

	for (int z = 0; z < world::chunkBlocks; ++z)
	{
		for (int x = 0; x < world::chunkBlocks; ++x)
		{
			const Column& column = ColumnAt(x, z);

			const int64_t lowest = std::min({ ColumnAt(x - 1, z).top, ColumnAt(x + 1, z).top, ColumnAt(x, z - 1).top, ColumnAt(x, z + 1).top });
			const bool bare = column.rocky || column.top - lowest >= cliffDrop;

			const int64_t worldX = in_x * world::chunkBlocks + x;
			const int64_t worldZ = in_z * world::chunkBlocks + z;

			for (int y = 0; y < world::chunkBlocks; ++y)
			{
				const int64_t worldY = in_y * world::chunkBlocks + y;
				const int64_t depth = column.top - 1 - worldY;

				world::BlockType type = world::airBlock;

				if (depth >= 0)
				{
					if (bare || depth >= soilDepth)
					{
						type = rock;
					}
					else
					{
						type = depth == 0 ? grass : dirt;
					}
				}

				// A quarter turn from the position, so a field of one block type does not line up
				const uint32_t turn = static_cast<uint32_t>(Hash(worldX, worldY, worldZ, seed) >> 62);

				blocks[world::ChunkBlockIndex(x, y, z)] = world::MakeBlock(type, turn);
			}
		}
	}

	world::SetChunk({ in_x, in_y, in_z }, blocks);
}
