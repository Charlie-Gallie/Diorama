#pragma once

#include "solar/core/DVec3.hpp"

#include <cmath>

namespace solar::world
{
	// How far from the origin anything can be along each axis, in metres. The renderer counts blocks in 32 bits, which reaches
	// about five times as far
	inline constexpr double furthestPosition = 1.0e8;

	// False for NaN and infinity too
	inline bool IsInWorld(const DVec3& in_position)
	{
		return std::abs(in_position.x) <= furthestPosition && std::abs(in_position.y) <= furthestPosition && std::abs(in_position.z) <= furthestPosition;
	}
}
