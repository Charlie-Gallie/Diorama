#pragma once

#include <array>
#include <cstddef>

#include "packages/BlockDrawing.hpp"

namespace solar
{
// A drawing while it is being aged. Effects change which part a voxel belongs to and how light it is, never its
// color, so that they work whatever the block is made of.
struct BlockSketch
{
	static constexpr int AIR = -1;

	// The number of the part, AIR, or one of the numbers the caller has for paint, rust and moss.
	std::array<int, std::tuple_size_v<BlockDrawing>> parts;

	// From 0, the darkest of the part, to 1.
	std::array<float, std::tuple_size_v<BlockDrawing>> shades;
};

// Where a block has aged. Each of its corners has or has not, and the blocks that meet at a corner agree about it, so
// whatever has aged carries on from one block to the next.
struct BlockAge
{
	// A bit for each corner, with x as the lowest and z as the highest.
	int corners = 0;

	// Two blocks with the same corners and different seeds look different, but still line up.
	int seed = 0;
};

// For a part without one.
inline constexpr int NO_GRAIN = 3;

// The way the grain of a part runs, as 0 to 2 for x to z. Found from how it is drawn.
int FindGrain(const BlockSketch& in_sketch, int in_part);

// What is done to one part, and what it turns into.
struct PartEffect
{
	int part = 0;
	int becomes = 0;

	// How far inside the edge of what has aged it stays.
	float cut = 0.0f;

	int grain = NO_GRAIN;
};

// Darker, as if dirt has settled, and with splits in it that follow the grain.
void Weather(int in_part, int in_grain, const BlockAge& in_age, BlockSketch& inout_sketch);

// Where the part is gone and what it becomes is seen, in flakes along the grain.
void WearThrough(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch);

// The same, but decided by the top of the block alone, as where grass is trodden away.
void TreadAway(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch);

// Patches that keep the ridges of what was there.
void Rust(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch);

// All over.
void Paint(int in_part, int in_paint, BlockSketch& inout_sketch);

// Soft clumps that start in the joints and cracks.
void GrowMoss(const PartEffect& in_effect, const BlockAge& in_age, BlockSketch& inout_sketch);
}
