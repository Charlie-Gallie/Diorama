#pragma once

#include <cstdint>

#include "solar/world/Block.hpp"

// Smooth noise over the land. Integers in, so the same place gets the same answer however far it is from the origin.
// Only the position inside a lattice cell is ever a float, and that is small wherever the cell is.

inline constexpr int BLOCKS_PER_METER = solar::world::voxelsPerMetre / solar::world::blockVoxels;

constexpr int64_t ToBlocks(float in_meters)
{
	return static_cast<int64_t>(in_meters * BLOCKS_PER_METER);
}

// Rounds towards negative infinity, so -1 is in cell -1 rather than cell 0.
int64_t FloorDivide(int64_t in_value, int64_t in_divisor);

// A place as a whole number of blocks plus a small offset, which is how a warped position stays exact far from the
// origin.
struct NoisePoint
{
	int64_t x = 0;
	int64_t z = 0;
	float offsetX = 0.0f;
	float offsetZ = 0.0f;
};

// Gradient noise with a lattice point every in_spacing blocks, roughly -0.7 to 0.7.
float Perlin(const NoisePoint& in_point, int64_t in_spacing, uint64_t in_seed);

// Octaves at half the spacing and half the strength each, stopping before the spacing gets too fine to mean anything.
float Fractal(const NoisePoint& in_point, int64_t in_spacing, int in_octaves, uint64_t in_seed);

// 0 at in_from and 1 at in_to, which can be either way round.
float SmoothStep(float in_from, float in_to, float in_value);
