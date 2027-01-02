#include "client/BlockEffects.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>

#include "solar/core/Math.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "solar/world/Block.hpp"

namespace solar
{
namespace
{
constexpr int SIZE = world::blockVoxels;

// A number for every voxel.
using Field = std::array<float, std::tuple_size_v<BlockDrawing>>;

size_t IndexOf(const IVec3& in_voxel)
{
	return static_cast<size_t>((in_voxel.z * SIZE + in_voxel.y) * SIZE + in_voxel.x);
}

template <typename Function>
void ForEachVoxel(Function&& in_function)
{
	for (int z = 0; z < SIZE; ++z)
	{
		for (int y = 0; y < SIZE; ++y)
		{
			for (int x = 0; x < SIZE; ++x)
			{
				in_function(IVec3(x, y, z));
			}
		}
	}
}

// From 0 to 1, and the same wherever the numbers are. Each use of it has an in_seed of its own.
float Noise(uint32_t in_seed, std::initializer_list<int> in_numbers)
{
	constexpr uint32_t STEPS = 1000;

	uint32_t hash = in_seed * 2654435761u + 12345u;

	for (const int number : in_numbers)
	{
		hash = (hash ^ static_cast<uint32_t>(number + 64)) * 1274126177u;
		hash ^= hash >> 15;
	}

	hash *= 2246822519u;
	hash ^= hash >> 13;

	return static_cast<float>(hash % STEPS) / static_cast<float>(STEPS - 1);
}

float Smooth(float in_value)
{
	return in_value * in_value * (3.0f - 2.0f * in_value);
}

// Noise without hard edges, with in_cells of it across the block each way. It comes round again at the far side, so
// that the same noise in the next block carries on from it.
float SoftNoise(uint32_t in_seed, const Vec3& in_place, const IVec3& in_cells)
{
	const Vec3 scaled = in_place * Vec3(in_cells);
	const Vec3 floor = glm::floor(scaled);
	const Vec3 between = scaled - floor;
	const IVec3 cell(floor);

	float sum = 0.0f;

	for (int corner = 0; corner < 8; ++corner)
	{
		const IVec3 step(corner & 1, (corner >> 1) & 1, corner >> 2);
		const IVec3 at = (cell + step) % in_cells;

		float weight = 1.0f;

		for (int axis = 0; axis < 3; ++axis)
		{
			const float along = Smooth(between[axis]);
			weight *= step[axis] == 1 ? along : 1.0f - along;
		}

		sum += weight * Noise(in_seed, { at.x, at.y, at.z });
	}

	return sum;
}

Vec3 MiddleOf(const IVec3& in_voxel)
{
	return (Vec3(in_voxel) + 0.5f) / static_cast<float>(SIZE);
}

// What frays the edge of what has aged. Drawn out along the grain if there is one.
Field MakeDetail(uint32_t in_seed, int in_grain)
{
	IVec3 broad(3);
	IVec3 fine(5);

	if (in_grain != NO_GRAIN)
	{
		broad = IVec3(5);
		fine = IVec3(SIZE);
		broad[in_grain] = 1;
		fine[in_grain] = 2;
	}

	Field detail;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const Vec3 place = MiddleOf(in_voxel);

		detail[IndexOf(in_voxel)] =
			0.62f * SoftNoise(in_seed, place, broad) + 0.38f * SoftNoise(in_seed + 1, place, fine);
	});

	return detail;
}

// 0 where two sides of the block meet, and 1 away from there. Only those edges are seen next to another block's, as
// the whole of a side is either seen or against something.
float AwayFromEdges(const IVec3& in_voxel)
{
	constexpr float WIDTH = 3.0f;

	IVec3 far = glm::min(in_voxel, IVec3(SIZE - 1) - in_voxel);
	std::sort(&far.x, &far.x + 3);

	return Smooth(std::min(static_cast<float>(far.y) / WIDTH, 1.0f));
}

// Everything that is the same for every block, as there may be thousands to age.
struct Tables
{
	static constexpr int CORNERS = 256;
	static constexpr int SEEDS = agedEndPatterns;

	// The corners blended between, for every way they can be.
	std::array<Field, CORNERS> spread;

	// By seed and then grain. They all agree along the edges of the block.
	std::array<std::array<Field, NO_GRAIN + 1>, SEEDS> details;

	Tables()
	{
		ForEachVoxel([this](const IVec3& in_voxel)
		{
			const Vec3 place = MiddleOf(in_voxel);

			for (int corners = 0; corners < CORNERS; ++corners)
			{
				float sum = 0.0f;

				for (int corner = 0; corner < 8; ++corner)
				{
					if (((corners >> corner) & 1) != 0)
					{
						sum += ((corner & 1) != 0 ? place.x : 1.0f - place.x) *
							((corner & 2) != 0 ? place.y : 1.0f - place.y) *
							((corner & 4) != 0 ? place.z : 1.0f - place.z);
					}
				}

				spread[static_cast<size_t>(corners)][IndexOf(in_voxel)] = sum;
			}
		});

		for (int grain = 0; grain <= NO_GRAIN; ++grain)
		{
			const Field shared = MakeDetail(100, grain);

			for (int seed = 0; seed < SEEDS; ++seed)
			{
				const Field own = MakeDetail(200 + static_cast<uint32_t>(seed) * 10, grain);
				Field& detail = details[static_cast<size_t>(seed)][static_cast<size_t>(grain)];

				ForEachVoxel([&](const IVec3& in_voxel)
				{
					// Calmer where it is shared, as that part is the same in every block.
					constexpr float CALM = 0.6f;

					const size_t index = IndexOf(in_voxel);
					const float edge = 0.5f + (shared[index] - 0.5f) * CALM;
					detail[index] = glm::mix(edge, own[index], AwayFromEdges(in_voxel));
				});
			}
		}
	}
};

const Tables& GetTables()
{
	// On the heap, as it is a few megabytes.
	static const std::unique_ptr<const Tables> tables = std::make_unique<const Tables>();

	return *tables;
}

// How far into what has aged each voxel is. Above 0 is inside.
class Reach
{
public:
	Reach(const BlockAge& in_age, int in_grain, float in_roughness) :
		spread(GetTables().spread[static_cast<size_t>(in_age.corners)]),
		detail(GetTables().details[static_cast<size_t>(in_age.seed % Tables::SEEDS)][static_cast<size_t>(in_grain)]),
		roughness(in_roughness)
	{
	}

	float At(const IVec3& in_voxel) const
	{
		const size_t index = IndexOf(in_voxel);
		return spread[index] - 0.5f + (detail[index] - 0.5f) * roughness;
	}

private:
	const Field& spread;
	const Field& detail;
	float roughness;
};

// How light something without a drawing of its own is.
float MottleAt(uint32_t in_seed, const IVec3& in_voxel)
{
	return 0.25f + 0.55f * Noise(in_seed, { in_voxel.x / 2, in_voxel.y / 2, in_voxel.z / 2 });
}
}

int FindGrain(const BlockSketch& in_sketch, int in_part)
{
	constexpr int UPRIGHT = 1;

	std::array<float, 3> changes{};
	std::array<int, 3> counts{};

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		if (in_sketch.parts[IndexOf(in_voxel)] != in_part)
		{
			return;
		}

		for (int axis = 0; axis < 3; ++axis)
		{
			IVec3 next = in_voxel;
			++next[axis];

			if (next[axis] < SIZE && in_sketch.parts[IndexOf(next)] == in_part)
			{
				changes[axis] += std::abs(in_sketch.shades[IndexOf(next)] - in_sketch.shades[IndexOf(in_voxel)]);
				++counts[axis];
			}
		}
	});

	for (int axis = 0; axis < 3; ++axis)
	{
		changes[axis] /= static_cast<float>(std::max(counts[axis], 1));
	}

	int grain = UPRIGHT;

	for (int axis = 0; axis < 3; ++axis)
	{
		// Clearly less, so that a drawing with no grain is not given one by chance.
		if (changes[axis] < changes[grain] * 0.9f)
		{
			grain = axis;
		}
	}

	return grain;
}

void Weather(int in_part, int in_grain, const BlockAge& in_age, BlockSketch& inout_sketch)
{
	constexpr float DIRT = 0.2f;
	constexpr float SPLIT = 0.3f;

	const int along = in_grain == NO_GRAIN ? 1 : in_grain;
	const Reach reach(in_age, in_grain, 0.9f);
	const auto seed = static_cast<uint32_t>(in_age.seed * 7 + in_age.corners);

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] != in_part)
		{
			return;
		}

		const float depth = reach.At(in_voxel);

		inout_sketch.shades[index] -= DIRT * Smooth(std::clamp(depth + 0.5f, 0.0f, 1.0f));

		// Each ends before the block does, as the next has splits of its own.
		const int across = in_voxel[along == 0 ? 1 : 0];
		const int across2 = in_voxel[along == 2 ? 1 : 2];
		const int start = 1 + static_cast<int>(Noise(seed + 21, { across, across2 }) * 4.0f);
		const int end = SIZE - 2 - static_cast<int>(Noise(seed + 22, { across, across2 }) * 4.0f);
		const bool isSplit = in_voxel[along] >= start && in_voxel[along] <= end &&
			Noise(seed + 23, { across, across2 }) < 0.16f;

		if (isSplit && depth > 0.0f)
		{
			inout_sketch.shades[index] -= SPLIT;
		}
	});
}

void WearThrough(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch)
{
	constexpr float LIP = 0.07f;

	const Reach reach(in_age, in_effect.grain, 1.3f);

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);
		const float depth = reach.At(in_voxel) - in_effect.cut;

		if (inout_sketch.parts[index] != in_effect.part)
		{
			return;
		}

		if (depth > 0.0f)
		{
			// The drawing may have it just beneath, and then it is seen as it is drawn there.
			const size_t beneath = IndexOf(glm::clamp(in_voxel, IVec3(1), IVec3(SIZE - 2)));

			if (inout_sketch.parts[beneath] == in_effect.becomes)
			{
				inout_sketch.shades[index] = inout_sketch.shades[beneath];
			}

			inout_sketch.parts[index] = in_effect.becomes;
		}
		else if (depth > -LIP)
		{
			// The edge of what is left lifts and catches the light.
			inout_sketch.shades[index] += 0.2f;
		}
	});
}

void TreadAway(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch)
{
	const Reach reach(in_age, NO_GRAIN, 1.7f);

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] != in_effect.part)
		{
			return;
		}

		const float depth = reach.At(IVec3(in_voxel.x, SIZE - 1, in_voxel.z)) - in_effect.cut;

		if (depth > 0.0f)
		{
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] = MottleAt(3 + static_cast<uint32_t>(in_age.seed), in_voxel);
		}
		else
		{
			// What is left is shorter and darker close to the bare ground.
			inout_sketch.shades[index] -= 0.16f * std::max(1.0f + depth * 4.0f, 0.0f);
		}
	});
}

void Rust(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch)
{
	const Reach reach(in_age, NO_GRAIN, 1.3f);
	const auto seed = static_cast<uint32_t>(in_age.seed);

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] == in_effect.part && reach.At(in_voxel) > in_effect.cut)
		{
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] = 0.5f * inout_sketch.shades[index] + 0.5f * MottleAt(53 + seed, in_voxel);
		}
	});
}

void Paint(int in_part, int in_paint, BlockSketch& inout_sketch)
{
	// What the drawing shows is kept, but softer and lighter than bare wood or stone.
	constexpr float BRIGHTNESS = 0.6f;
	constexpr float RELIEF = 0.55f;

	for (size_t index = 0; index < inout_sketch.parts.size(); ++index)
	{
		if (inout_sketch.parts[index] == in_part)
		{
			inout_sketch.parts[index] = in_paint;
			inout_sketch.shades[index] = BRIGHTNESS + RELIEF * (inout_sketch.shades[index] - 0.55f);
		}
	}
}

void GrowMoss(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch)
{
	// How much sooner it takes hold of the darkest shade than of the lightest.
	constexpr float SHELTER = 0.45f;

	const Reach reach(in_age, NO_GRAIN, 1.5f);
	const auto seed = static_cast<uint32_t>(in_age.seed);

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] != in_effect.part)
		{
			return;
		}

		const float shade = std::clamp(inout_sketch.shades[index], 0.0f, 1.0f);
		const float inside = reach.At(in_voxel) - in_effect.cut;

		// Only towards the edge. Further in it has covered everything, or every block would show the same gaps.
		const float shelter = (0.45f - shade) * SHELTER * (1.0f - Smooth(std::clamp(inside * 2.5f, 0.0f, 1.0f)));
		const float depth = inside + shelter;

		if (depth > 0.0f)
		{
			// Thin and dark at the edge, and lighter where it is thick.
			inout_sketch.parts[index] = in_effect.becomes;
			const float speckle = Noise(32 + seed, { in_voxel.x, in_voxel.y, in_voxel.z });
			inout_sketch.shades[index] = 0.15f + std::min(depth, 0.6f) * 0.9f + 0.25f * speckle;
		}
	});
}
}
