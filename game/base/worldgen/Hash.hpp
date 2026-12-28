#pragma once

#include <cstdint>

// Whole numbers in and a well mixed number out, so the same place always gets the same answer however far
// it is from the origin
inline uint64_t Hash(int64_t in_x, int64_t in_y, int64_t in_z, uint64_t in_seed)
{
	uint64_t hash = in_seed;
	hash ^= static_cast<uint64_t>(in_x) * 0x9E3779B97F4A7C15ull;
	hash ^= static_cast<uint64_t>(in_y) * 0xC2B2AE3D27D4EB4Full;
	hash ^= static_cast<uint64_t>(in_z) * 0x165667B19E3779F9ull;

	hash ^= hash >> 31;
	hash *= 0xBF58476D1CE4E5B9ull;
	hash ^= hash >> 29;
	hash *= 0x94D049BB133111EBull;
	hash ^= hash >> 32;

	return hash;
}
