#include "Hash.hpp"
#include "TestHouse.hpp"
#include "Underground.hpp"
#include "Village.hpp"
#include "solar/Module.hpp"
#include "solar/text/Format.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

using namespace solar;

// The terrain: its shape and what it is made of. Anything standing on it is placed afterwards as blocks of
// its own, by passes that know nothing of how the terrain came about. The village is the first of them,
// and what is dug out below it the second
namespace
{
// Grass from the driest to the wettest.
constexpr std::array<std::string_view, 7> MOISTURES = { "parched", "dry", "pale", "plain", "fresh", "lush", "marsh" };
constexpr int PLAIN = 3;

std::array<world::BlockType, MOISTURES.size()> grass;
std::array<world::BlockType, MOISTURES.size()> grassFlowers;

// Only the driest wears through by itself.
constexpr int WORN_MOISTURES = 3;
std::array<world::BlockType, WORN_MOISTURES> grassWorn;
std::array<world::BlockType, WORN_MOISTURES> grassOld;

world::BlockType dirt = world::airBlock;
world::BlockType gravel = world::airBlock;
world::BlockType rock = world::airBlock;
world::BlockType rockPale = world::airBlock;
world::BlockType rockDark = world::airBlock;
world::BlockType rockMoss = world::airBlock;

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
	{ 1.0f, 0.0f },
	{ 0.924f, 0.383f },
	{ 0.707f, 0.707f },
	{ 0.383f, 0.924f },
	{ 0.0f, 1.0f },
	{ -0.383f, 0.924f },
	{ -0.707f, 0.707f },
	{ -0.924f, 0.383f },
	{ -1.0f, 0.0f },
	{ -0.924f, -0.383f },
	{ -0.707f, -0.707f },
	{ -0.383f, -0.924f },
	{ 0.0f, -1.0f },
	{ 0.383f, -0.924f },
	{ 0.707f, -0.707f },
	{ 0.924f, -0.383f },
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

	// What the ground wears here, and what rock lies under it
	world::BlockType turf = world::airBlock;
	world::BlockType stone = world::airBlock;

	// Damp enough for moss to grow over bare rock
	bool damp = false;
};

// How a place is dressed. Everything comes from a few broad patches a few metres to tens of metres
// across, so the ground changes as you walk rather than from one block to the next. Each block shifts
// the thresholds a little, which frays the edge between two patches instead of drawing a line
void Dress(Column& inout_column, const Point& in_point, float in_outcrop, uint64_t in_seed)
{
	const uint64_t hash = Hash(in_point.x, 0, in_point.z, in_seed + 20);
	const float fray = (static_cast<float>(hash & 0xFFu) / 255.0f - 0.5f) * 0.12f;

	const float moisture = Fractal(in_point, Blocks(30.0f), 2, in_seed + 21) + fray;
	const float patch = Perlin(in_point, Blocks(7.0f), in_seed + 22) + fray;
	const float strata = Perlin(in_point, Blocks(90.0f), in_seed + 23) + fray * 0.5f;

	inout_column.damp = moisture > 0.05f;
	inout_column.stone = strata > 0.16f ? rockPale : (strata < -0.16f ? rockDark : rock);

	constexpr float MOISTURE_STEP = 0.11f;

	const int wettest = static_cast<int>(MOISTURES.size()) - 1;
	const int step = PLAIN + static_cast<int>(std::floor(moisture / MOISTURE_STEP + 0.5f));
	const auto wetness = static_cast<size_t>(std::clamp(step, 0, wettest));

	inout_column.turf = grass[wetness];

	// The driest ground wears through in places, by degrees.
	if (wetness < grassWorn.size() && patch > 0.14f)
	{
		inout_column.turf = patch > 0.34f ? dirt : (patch > 0.24f ? grassOld[wetness] : grassWorn[wetness]);
	}

	// Meadow flowers in drifts, thinning out rather than stopping
	if (patch < -0.24f && (hash >> 8) % 3 == 0)
	{
		inout_column.turf = grassFlowers[wetness];
	}

	// Loose stones lie around the foot of an outcrop
	if (in_outcrop > 0.08f && patch + in_outcrop > 0.2f)
	{
		inout_column.turf = gravel;
	}
}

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

	// Flat where the village stands and the player starts
	const float distance = static_cast<float>(std::max(std::abs(in_x), std::abs(in_z))) / blocksPerMetre;
	const float wildness = SmoothStep(village::flatRadius, village::flatRadius + 22.0f, distance);

	Column column;
	column.top = static_cast<int64_t>(std::floor(height * wildness * blocksPerMetre + 0.5f));
	column.rocky = outcrop * wildness > 0.5f;

	Dress(column, point, outcrop * wildness, in_seed);

	return column;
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
	for (size_t index = 0; index < MOISTURES.size(); ++index)
	{
		const std::string_view moisture = MOISTURES[index];

		grass[index] = world::FindBlockType(text::Format("base:grass[moisture={}]", moisture));
		grassFlowers[index] = world::FindBlockType(text::Format("base:grass[moisture={},growth=flowers]", moisture));

		if (index < grassWorn.size())
		{
			grassWorn[index] = world::FindBlockType(text::Format("base:grass[moisture={},wear=worn]", moisture));
			grassOld[index] = world::FindBlockType(text::Format("base:grass[moisture={},wear=old]", moisture));
		}
	}

	dirt = world::FindBlockType("base:dirt");
	gravel = world::FindBlockType("base:gravel");
	rock = world::FindBlockType("base:rock");
	rockPale = world::FindBlockType("base:rock_pale");
	rockDark = world::FindBlockType("base:rock_dark");
	rockMoss = world::FindBlockType("base:rock_moss");

	village::Initialize();
	underground::Initialize();
	testhouse::Initialize();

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

			for (int y = 0; y < world::chunkBlocks; ++y)
			{
				const int64_t worldY = in_y * world::chunkBlocks + y;
				const int64_t depth = column.top - 1 - worldY;

				world::BlockType type = world::airBlock;

				if (depth >= 0)
				{
					if (bare || depth >= soilDepth)
					{
						type = depth == 0 && column.damp ? rockMoss : column.stone;
					}
					else
					{
						type = depth == 0 ? column.turf : dirt;
					}
				}

				blocks[world::ChunkBlockIndex(x, y, z)] = world::MakeBlock(type);
			}
		}
	}

	village::Place({ in_x, in_y, in_z }, seed, blocks);
	underground::Place({ in_x, in_y, in_z }, seed, blocks);
	testhouse::Place({ in_x, in_y, in_z }, blocks);

	world::SetChunk({ in_x, in_y, in_z }, blocks);
}
