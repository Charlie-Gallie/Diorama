#pragma once

#include <algorithm>
#include <array>
#include <cmath>

// Where the land is level, so that nothing built there stands on a slope. Around each the hills come back slowly.
struct Flat
{
	// In meters, as a square with this much from its middle to each side.
	float x = 0.0f;
	float z = 0.0f;
	float reach = 0.0f;
};

inline constexpr std::array<Flat, 2> FLATS = { {
	// The garage, with the stair to the caves.
	{ .x = 0.0f, .z = 2.0f, .reach = 19.0f },

	// The test house, with its tunnel and its cave.
	{ .x = 97.0f, .z = 15.0f, .reach = 12.0f },
} };

// How far a place is from the nearest of them, in meters. 0 on them.
inline float DistanceToFlat(float in_xMeters, float in_zMeters)
{
	float nearest = 1.0e9f;

	for (const Flat& flat : FLATS)
	{
		const float away = std::max(std::abs(in_xMeters - flat.x), std::abs(in_zMeters - flat.z));
		nearest = std::min(nearest, std::max(away - flat.reach, 0.0f));
	}

	return nearest;
}
