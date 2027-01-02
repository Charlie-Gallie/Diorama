#pragma once

#include <array>

// Where the land is level, so that nothing built there stands on a slope. Around each the hills come back slowly.
struct Flat
{
	// In meters, as a square with this much from its middle to each side.
	float x = 0.0f;
	float z = 0.0f;
	float reach = 0.0f;

	// At the height of 0 that what is built there was made for, rather than that of the land.
	bool isAtZero = false;
};

inline constexpr std::array<Flat, 7> FLATS = { {
	// The garage, with the stair to the caves.
	{ .x = 0.0f, .z = 2.0f, .reach = 19.0f, .isAtZero = true },

	// The test house, with its tunnel and its cave.
	{ .x = 97.0f, .z = 15.0f, .reach = 12.0f, .isAtZero = true },

	// Kept for three houses, a barn and a ruin.
	{ .x = -44.0f, .z = 36.0f, .reach = 7.0f },
	{ .x = 8.0f, .z = 64.0f, .reach = 7.0f },
	{ .x = 46.0f, .z = 42.0f, .reach = 7.0f },
	{ .x = 48.0f, .z = -30.0f, .reach = 9.0f },
	{ .x = -46.0f, .z = -36.0f, .reach = 6.0f },
} };
