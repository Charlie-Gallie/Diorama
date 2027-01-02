#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "Garage.hpp"
#include "Hash.hpp"
#include "Land.hpp"
#include "Noise.hpp"
#include "TestHouse.hpp"
#include "Trails.hpp"
#include "Underground.hpp"
#include "solar/Module.hpp"
#include "solar/text/Format.hpp"
#include "solar/world/World.hpp"

using namespace solar;

// The terrain: its shape and what it is made of. Anything standing on it is placed afterwards as blocks of
// its own, by passes that know nothing of how the terrain came about. The garage is the first of them,
// and what is dug out below it the second
namespace
{
// Grass from the driest to the WETTEST.
constexpr std::array<std::string_view, 7> MOISTURES = { "parched", "dry", "pale", "plain", "fresh", "lush", "marsh" };
constexpr int PLAIN = 3;

std::array<world::BlockType, MOISTURES.size()> grass;
std::array<world::BlockType, MOISTURES.size()> grassFlowers;

// Only the driest wears through by itself. The rest is where somebody walks.
constexpr size_t WORN_MOISTURES = 3;
std::array<world::BlockType, MOISTURES.size()> grassWorn;
std::array<world::BlockType, MOISTURES.size()> grassOld;
std::array<world::BlockType, MOISTURES.size()> grassBare;

world::BlockType dirt = world::airBlock;
world::BlockType gravel = world::airBlock;
world::BlockType rock = world::airBlock;
world::BlockType rockPale = world::airBlock;
world::BlockType rockDark = world::airBlock;
world::BlockType rockMoss = world::airBlock;

// Blocks of earth under the grass before rock begins
constexpr int64_t soilDepth = 4;

// A drop this many blocks or more beside a column is a cliff, so its top shows rock rather than grass
constexpr int64_t cliffDrop = 3;

// One chunk, filled here and handed to the engine. A global rather than a local, because 128 KB
// would overflow a module's stack
std::array<world::BlockEntry, world::chunkBlockCount> blocks;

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
void Dress(
	Column& inout_column,
	const NoisePoint& in_point,
	float in_outcrop,
	const trails::Wear& in_wear,
	uint64_t in_seed
)
{
	const uint64_t hash = Hash(in_point.x, 0, in_point.z, in_seed + 20);
	const float fray = (static_cast<float>(hash & 0xFFu) / 255.0f - 0.5f) * 0.12f;

	const float moisture = Fractal(in_point, ToBlocks(30.0f), 2, in_seed + 21) + fray;
	const float patch = Perlin(in_point, ToBlocks(7.0f), in_seed + 22) + fray;
	const float strata = Perlin(in_point, ToBlocks(90.0f), in_seed + 23) + fray * 0.5f;

	inout_column.damp = moisture > 0.05f;
	inout_column.stone = strata > 0.16f ? rockPale : (strata < -0.16f ? rockDark : rock);

	constexpr float MOISTURE_STEP = 0.11f;
	constexpr float BARELY_WORN = 0.2f;

	const auto toWetness = [](float in_moisture)
	{
		constexpr int WETTEST = static_cast<int>(MOISTURES.size()) - 1;
		const int step = PLAIN + static_cast<int>(std::floor(in_moisture / MOISTURE_STEP + 0.5f));
		return static_cast<size_t>(std::clamp(step, 0, WETTEST));
	};

	// Grass that is walked on dries out, which shows a trail where it has not worn through.
	const size_t wetness = toWetness(moisture - in_wear.dryness * 0.15f);

	inout_column.turf = grass[wetness];

	// The driest ground wears through in places by itself, by degrees.
	const float ownWear = toWetness(moisture) < WORN_MOISTURES ? (patch - 0.14f) * 2.5f + BARELY_WORN : 0.0f;
	const float wear = std::max(ownWear, in_wear.amount + fray * 0.5f);

	if (wear > BARELY_WORN)
	{
		const size_t trailWetness = std::clamp<size_t>(wetness, PLAIN - 1, PLAIN + 1);
		const bool isTrail = wear > ownWear;

		// A trail shows the same earth all along, as the three in the middle all have the plain one under them. What is
		// half worn has too much grass left to do so, and is left out where the grass is another color.
		if (wear > 0.7f || (isTrail && wear > 0.58f))
		{
			inout_column.turf = grassBare[isTrail ? trailWetness : wetness];
		}
		else if (wear > 0.45f && (isTrail == false || wetness == trailWetness))
		{
			inout_column.turf = grassOld[wetness];
		}
		else
		{
			inout_column.turf = grassWorn[wetness];
		}
	}

	// Meadow flowers in drifts, thinning out rather than stopping
	if (wear <= BARELY_WORN && patch < -0.24f && (hash >> 8) % 3 == 0)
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
	const trails::Wear wear = trails::GetWear(in_x, in_z, in_seed);
	const Land land = GetLand(in_x, in_z, in_seed);

	// Nobody walks over an outcrop if they can help it, so it stays clear of them.
	const float outcrop = land.outcrop * SmoothStep(1.5f, 6.0f, wear.distance);

	const float height = land.height + GetCrags(in_x, in_z, in_seed) * outcrop;

	Column column;
	column.top = static_cast<int64_t>(std::floor(height * BLOCKS_PER_METER + 0.5f));
	column.rocky = outcrop > 0.5f;

	Dress(column, { in_x, in_z }, outcrop, wear, in_seed);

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

		grassWorn[index] = world::FindBlockType(text::Format("base:grass[moisture={},wear=worn]", moisture));
		grassOld[index] = world::FindBlockType(text::Format("base:grass[moisture={},wear=old]", moisture));
		grassBare[index] = world::FindBlockType(text::Format("base:grass[moisture={},wear=bare]", moisture));
	}

	dirt = world::FindBlockType("base:dirt");
	gravel = world::FindBlockType("base:gravel");
	rock = world::FindBlockType("base:rock");
	rockPale = world::FindBlockType("base:rock_pale");
	rockDark = world::FindBlockType("base:rock_dark");
	rockMoss = world::FindBlockType("base:rock_moss");

	garage::Initialize();
	underground::Initialize();
	testhouse::Initialize();

	// A rebuilt generator may come with a new seed or new rules
	haveColumns = false;
	trails::Forget();
}

void OnGenerateChunk(int64_t in_x, int64_t in_y, int64_t in_z)
{
	const uint64_t seed = world::GetSeed();

	trails::Prepare(in_x, in_z, seed);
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

	garage::Place({ in_x, in_y, in_z }, seed, blocks);
	underground::Place({ in_x, in_y, in_z }, seed, blocks);
	testhouse::Place({ in_x, in_y, in_z }, blocks);

	world::SetChunk({ in_x, in_y, in_z }, blocks);
}
