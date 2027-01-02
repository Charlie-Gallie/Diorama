#include "Land.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "Flats.hpp"
#include "Noise.hpp"

namespace
{
// How far from something level the hills are themselves again, in meters.
constexpr float FLAT_EDGE = 22.0f;

// Warped, so hills wander rather than following the lattice.
NoisePoint Warp(int64_t in_x, int64_t in_z, uint64_t in_seed)
{
	const NoisePoint point = { in_x, in_z };
	const auto reach = static_cast<float>(ToBlocks(6.0f));

	return {
		.x = in_x,
		.z = in_z,
		.offsetX = Fractal(point, ToBlocks(28.0f), 3, in_seed + 1) * reach,
		.offsetZ = Fractal(point, ToBlocks(28.0f), 3, in_seed + 2) * reach,
	};
}

// Broad, low rolls with gentle hills on them, in meters.
float GetHills(int64_t in_x, int64_t in_z, uint64_t in_seed)
{
	const float rolls = Perlin({ in_x, in_z }, ToBlocks(160.0f), in_seed + 3);
	const float hills = Fractal(Warp(in_x, in_z, in_seed), ToBlocks(40.0f), 3, in_seed + 4);

	return rolls * 4.5f + hills * 1.6f;
}

// How high each flat is, worked out once for a seed.
const std::array<float, FLATS.size()>& GetLevels(uint64_t in_seed)
{
	static std::array<float, FLATS.size()> levels = {};
	static uint64_t levelsSeed = 0;
	static bool hasLevels = false;

	if (hasLevels && levelsSeed == in_seed)
	{
		return levels;
	}

	for (size_t index = 0; index < FLATS.size(); ++index)
	{
		const Flat& flat = FLATS[index];
		const float height = flat.isAtZero ? 0.0f : GetHills(ToBlocks(flat.x), ToBlocks(flat.z), in_seed);

		// On a whole block, as a floor has to be.
		levels[index] = std::round(height * BLOCKS_PER_METER) / BLOCKS_PER_METER;
	}

	levelsSeed = in_seed;
	hasLevels = true;

	return levels;
}
}

Land GetLand(int64_t in_x, int64_t in_z, uint64_t in_seed)
{
	// Rare outcrops of rock.
	Land land = {
		.height = GetHills(in_x, in_z, in_seed),
		.outcrop = SmoothStep(0.32f, 0.45f, Perlin({ in_x, in_z }, ToBlocks(60.0f), in_seed + 6)),
	};

	const float x = static_cast<float>(in_x) / BLOCKS_PER_METER;
	const float z = static_cast<float>(in_z) / BLOCKS_PER_METER;
	const std::array<float, FLATS.size()>& levels = GetLevels(in_seed);

	for (size_t index = 0; index < FLATS.size(); ++index)
	{
		const Flat& flat = FLATS[index];
		const float aside = std::max(std::abs(x - flat.x) - flat.reach, 0.0f);
		const float along = std::max(std::abs(z - flat.z) - flat.reach, 0.0f);
		const float distance = std::hypot(aside, along);
		const float wildness = SmoothStep(0.0f, FLAT_EDGE, distance);

		land.height = levels[index] + (land.height - levels[index]) * wildness;
		land.outcrop *= wildness;
	}

	return land;
}

float GetCrags(int64_t in_x, int64_t in_z, uint64_t in_seed)
{
	// Ridged, so they break into faces rather than swelling like the hills.
	const float ridged = 1.0f - std::abs(Fractal(Warp(in_x, in_z, in_seed), ToBlocks(4.0f), 3, in_seed + 7));

	return ridged * ridged * 1.6f + 0.3f;
}
