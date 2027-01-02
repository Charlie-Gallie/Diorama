#pragma once

#include <cstdint>

// The shape of the land, before anybody walked or built on it.
struct Land
{
	// Where the ground ends, in meters, without what an outcrop adds to it.
	float height = 0.0f;

	// How much of an outcrop of rock there is, from 0 to 1.
	float outcrop = 0.0f;
};

// Places are in blocks.
Land GetLand(int64_t in_x, int64_t in_z, uint64_t in_seed);

// How far the rocks of an outcrop stick out, in meters.
float GetCrags(int64_t in_x, int64_t in_z, uint64_t in_seed);
