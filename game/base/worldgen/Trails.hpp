#pragma once

#include <cstdint>

// Where people have walked for long enough to wear the grass away. Trails go from place to place, between a few that
// are named here and one in every stretch of land further out, and each finds its own way: around what is steep or in
// the way, and never quite straight.
namespace trails
{
struct Wear
{
	// How worn the ground is, from 0 to about 1.
	float amount = 0.0f;

	// How dry it is from being walked on, from 0 to 1. Further out than it is worn.
	float dryness = 0.0f;

	// How far it is to the middle of the nearest trail, in meters, if that is close.
	float distance = 1.0e9f;
};

// Finds the trails that come near a chunk. Needed before GetWear is asked about places in it, or right beside it.
void Prepare(int64_t in_chunkX, int64_t in_chunkZ, uint64_t in_seed);

// Places are in blocks.
Wear GetWear(int64_t in_x, int64_t in_z, uint64_t in_seed);

// For when the rules may have changed.
void Forget();
}
