#include "client/BlockEffects.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "solar/core/Math.hpp"
#include "solar/world/Block.hpp"

namespace solar
{
namespace
{
constexpr int SIZE = world::blockVoxels;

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

// Blotches a few voxels across rather than single voxels, which would only be grain.
float Patches(uint32_t in_seed, const IVec3& in_voxel)
{
	const float broad = Noise(in_seed, { in_voxel.x / 3, in_voxel.y / 3, in_voxel.z / 3 });
	const float fine = Noise(in_seed + 1, { (in_voxel.x + 1) / 2, (in_voxel.y + 1) / 2, (in_voxel.z + 1) / 2 });

	return 0.6f * broad + 0.4f * fine;
}

// How far a voxel is from the outside of the block.
int DepthOf(const IVec3& in_voxel)
{
	const IVec3 nearest = glm::min(in_voxel, IVec3(SIZE - 1) - in_voxel);

	return std::min({ nearest.x, nearest.y, nearest.z });
}

// How dark one of a few shades is in a patch of something without a drawing of its own.
float MottleAt(uint32_t in_seed, const IVec3& in_voxel)
{
	return 0.25f + 0.55f * Noise(in_seed, { in_voxel.x / 2, in_voxel.y / 2, in_voxel.z / 2 });
}

// The way the grain runs, which is the way along which the shade changes least. Upright without one.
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

// A voxel as how far along the grain it is, and where it is across it.
struct Grained
{
	int along = 0;
	int across = 0;
	int across2 = 0;
};

Grained ToGrain(const IVec3& in_voxel, int in_grain)
{
	return {
		.along = in_voxel[in_grain],
		.across = in_voxel[in_grain == 0 ? 1 : 0],
		.across2 = in_voxel[in_grain == 2 ? 1 : 2],
	};
}
}

void Crack(int in_part, Amount in_amount, bool in_hasGrain, uint32_t in_seed, BlockSketch& inout_sketch)
{
	if (in_amount == Amount::NONE)
	{
		return;
	}

	constexpr float DARKER = 0.34f;

	const float amount = in_amount == Amount::MUCH ? 1.0f : 0.45f;
	const int grain = in_hasGrain ? FindGrain(inout_sketch, in_part) : 1;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] != in_part)
		{
			return;
		}

		const Grained at = ToGrain(in_voxel, grain);
		const bool isSplit = Noise(in_seed + 21, { at.across, at.across2 }) < 0.22f * amount &&
			Noise(in_seed + 22, { at.along / 4, at.across, at.across2 }) < 0.6f;

		if (isSplit == false)
		{
			return;
		}

		inout_sketch.shades[index] -= DARKER;

		const float chip = Noise(in_seed + 23, { at.along / 2, at.across, at.across2 });

		if (DepthOf(in_voxel) == 0 && chip < 0.9f * amount - 0.35f)
		{
			inout_sketch.parts[index] = BlockSketch::AIR;
		}
	});
}

void WearThrough(const PartEffect& in_effect, bool in_isFromAbove, uint32_t in_seed, BlockSketch& inout_sketch)
{
	if (in_effect.amount == Amount::NONE)
	{
		return;
	}

	const float share = in_effect.amount == Amount::MUCH ? 0.55f : 0.34f;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);
		const IVec3 place(in_voxel.x, in_isFromAbove ? 0 : in_voxel.y, in_voxel.z);

		if (inout_sketch.parts[index] == in_effect.part && Patches(in_seed + 11, place) < share)
		{
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] = MottleAt(in_seed + 3, in_voxel);
		}
	});
}

void Rust(const PartEffect& in_effect, uint32_t in_seed, BlockSketch& inout_sketch)
{
	if (in_effect.amount == Amount::NONE)
	{
		return;
	}

	const float share = in_effect.amount == Amount::MUCH ? 0.62f : 0.34f;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] == in_effect.part && Patches(in_seed + 51, in_voxel) < share)
		{
			// Keeps some of the shade that was there, so that ridges still show.
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] = 0.5f * inout_sketch.shades[index] + 0.5f * MottleAt(in_seed + 53, in_voxel);
		}
	});
}

void Paint(const PartEffect& in_effect, bool in_hasGrain, uint32_t in_seed, BlockSketch& inout_sketch)
{
	constexpr std::array<float, 3> FLAKED = { 0.0f, 0.3f, 0.5f };

	// What the drawing shows is kept, but softer and lighter than bare wood or stone.
	constexpr float BRIGHTNESS = 0.6f;
	constexpr float RELIEF = 0.55f;

	const float flaked = FLAKED[static_cast<size_t>(in_effect.amount)];
	const int grain = in_hasGrain ? FindGrain(inout_sketch, in_effect.part) : 1;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (inout_sketch.parts[index] != in_effect.part)
		{
			return;
		}

		const Grained at = ToGrain(in_voxel, grain);
		const float broad = Noise(in_seed + 41, { at.along / 4, at.across / 2, at.across2 / 2 });
		const float fine = Noise(in_seed + 42, { at.along / 2, at.across, at.across2 });

		if (0.5f * broad + 0.5f * fine >= flaked)
		{
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] = BRIGHTNESS + RELIEF * (inout_sketch.shades[index] - 0.55f);
		}
	});
}

void GrowMoss(const PartEffect& in_effect, uint32_t in_seed, BlockSketch& inout_sketch)
{
	if (in_effect.amount == Amount::NONE)
	{
		return;
	}

	const float amount = in_effect.amount == Amount::MUCH ? 0.66f : 0.4f;

	// Looked at as it was, or every voxel that grows moss would change what is above the next.
	const BlockSketch before = inout_sketch;

	ForEachVoxel([&](const IVec3& in_voxel)
	{
		const size_t index = IndexOf(in_voxel);

		if (before.parts[index] != in_effect.part || DepthOf(in_voxel) > 1)
		{
			return;
		}

		const IVec3 above = in_voxel + IVec3(0, 1, 0);
		const bool isOpen = above.y >= SIZE || before.parts[IndexOf(above)] == BlockSketch::AIR;
		const float share = amount * (0.42f + (isOpen ? 0.45f : 0.0f) + (in_voxel.y >= 7 ? 0.22f : 0.0f));

		if (Patches(in_seed + 31, IVec3(in_voxel.x, in_voxel.y / 2, in_voxel.z)) < share)
		{
			inout_sketch.parts[index] = in_effect.becomes;
			inout_sketch.shades[index] =
				0.3f + 0.6f * Noise(in_seed + 32, { in_voxel.x / 2, in_voxel.y, in_voxel.z / 2 });
		}
	});
}
}
