#pragma once

#include <cmath>
#include <cstdint>

#include "Hash.hpp"

// An even share from 0 to 1 for a place, with nothing to do with its neighbors.
inline float ShareAt(int in_x, int in_y, int in_z, uint64_t in_seed)
{
	return static_cast<float>(Hash(in_x, in_y, in_z, in_seed) >> 40) / static_cast<float>(1 << 24);
}

// Smooth from one place to the next, from 0 to 1, in patches about in_size blocks across.
inline float PatchAt(int in_x, int in_z, int in_size, uint64_t in_seed)
{
	const float x = static_cast<float>(in_x) / static_cast<float>(in_size);
	const float z = static_cast<float>(in_z) / static_cast<float>(in_size);
	const float cellX = std::floor(x);
	const float cellZ = std::floor(z);

	const auto fade = [](float in_value)
	{
		return in_value * in_value * (3.0f - 2.0f * in_value);
	};

	const auto corner = [&](int in_offsetX, int in_offsetZ)
	{
		return ShareAt(static_cast<int>(cellX) + in_offsetX, 0, static_cast<int>(cellZ) + in_offsetZ, in_seed);
	};

	const float alongX = fade(x - cellX);
	const float alongZ = fade(z - cellZ);
	const float near = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * alongX;
	const float far = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * alongX;

	return near + (far - near) * alongZ;
}
