#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "packages/BlockDrawing.hpp"
#include "packages/BlockFile.hpp"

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

// How far along something is, as the names of the options have it.
enum class Amount
{
	NONE,
	SOME,
	MUCH,
};

// What is done to one part, and what it turns into.
struct PartEffect
{
	int part = 0;
	Amount amount = Amount::NONE;
	int becomes = 0;
};

// Every one of them comes out the same each time for the same in_seed, and looks different with another.

// Dark splits, along the grain of wood if in_hasGrain, and chips gone from the surface beside them.
void Crack(int in_part, Amount in_amount, bool in_hasGrain, uint32_t in_seed, BlockSketch& inout_sketch);

// Patches where the part is gone and what it becomes is seen, as where grass is trodden away.
void WearThrough(const PartEffect& in_effect, bool in_isFromAbove, uint32_t in_seed, BlockSketch& inout_sketch);

// Patches of rust, in from the edges.
void Rust(const PartEffect& in_effect, uint32_t in_seed, BlockSketch& inout_sketch);

// Paint all over, flaked away by in_effect.amount.
void Paint(const PartEffect& in_effect, bool in_hasGrain, uint32_t in_seed, BlockSketch& inout_sketch);

// Over what faces the sky, and down from there.
void GrowMoss(const PartEffect& in_effect, uint32_t in_seed, BlockSketch& inout_sketch);
}
