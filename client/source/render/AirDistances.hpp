#pragma once

#include <cstdint>
#include <vector>

#include "solar/core/Math.hpp"

namespace solar
{
// Writes into every voxel of air how far the nearest solid one is, so that a ray can cross the space between at once.
// Counted in voxels along whichever axis is furthest, and stored as shader::voxelAir plus the distance.
// Solid voxels are left as they are.
void StoreAirDistances(const IVec3& in_size, std::vector<uint8_t>& inout_voxels);
}
