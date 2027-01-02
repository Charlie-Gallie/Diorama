#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "solar/world/Block.hpp"

namespace solar
{
// Every voxel of a block, as an index into its shades, where 0 is air. X varies fastest, then Y, then Z.
using BlockDrawing = std::array<uint8_t, size_t{ world::blockVoxels } * world::blockVoxels * world::blockVoxels>;
}
