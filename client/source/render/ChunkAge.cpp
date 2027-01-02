#include "render/ChunkAge.hpp"

#include <algorithm>
#include <cmath>

namespace solar
{
namespace
{
uint32_t Hash(const IVec3& in_place, uint32_t in_seed)
{
	uint32_t hash = static_cast<uint32_t>(in_place.x) * 73856093u ^ static_cast<uint32_t>(in_place.y) * 19349663u ^
		static_cast<uint32_t>(in_place.z) * 83492791u ^ in_seed * 2654435761u;
	hash ^= hash >> 15;
	hash *= 2246822519u;
	hash ^= hash >> 13;
	hash *= 3266489917u;

	return hash ^ (hash >> 16);
}

float ToShare(uint32_t in_hash)
{
	return static_cast<float>(in_hash >> 8) / static_cast<float>(0xFFFFFF);
}

int FloorDivide(int in_value, int in_divisor)
{
	return in_value >= 0 ? in_value / in_divisor : -((in_divisor - 1 - in_value) / in_divisor);
}

// Smooth noise from 0 to 1 that changes over in_cell blocks.
float Noise(const IVec3& in_place, int in_cell, uint32_t in_seed)
{
	const IVec3 cell(
		FloorDivide(in_place.x, in_cell), FloorDivide(in_place.y, in_cell), FloorDivide(in_place.z, in_cell)
	);
	const Vec3 between = Vec3(in_place - cell * in_cell) / static_cast<float>(in_cell);
	const Vec3 along = between * between * (3.0f - 2.0f * between);

	float sum = 0.0f;

	for (int corner = 0; corner < 8; ++corner)
	{
		const IVec3 step(corner & 1, (corner >> 1) & 1, corner >> 2);
		const float weight = (step.x == 1 ? along.x : 1.0f - along.x) * (step.y == 1 ? along.y : 1.0f - along.y) *
			(step.z == 1 ? along.z : 1.0f - along.z);

		sum += weight * ToShare(Hash(cell + step, in_seed));
	}

	return sum;
}
}

uint8_t ChunkAge::GetResistance(const IVec3& in_corner)
{
	uint8_t& resistance = resistances[static_cast<size_t>((in_corner.z * SIDE + in_corner.y) * SIDE + in_corner.x)];

	if (resistance != 0)
	{
		return resistance;
	}

	// A chunk's number times its size could be too much for an int, but only thousands of kilometers out.
	const IVec3 place = chunk * world::chunkBlocks + in_corner;
	const float noise = 0.5f * Noise(place, 9, 1) + 0.32f * Noise(place, 4, 2) + 0.18f * ToShare(Hash(place, 3));

	// Close to a normal distribution, which this turns into an even one.
	constexpr float MIDDLE = 0.5f;
	constexpr float SPREAD = 0.115f;
	const float share = 0.5f * std::erfc((MIDDLE - noise) / (SPREAD * std::sqrt(2.0f)));

	resistance = static_cast<uint8_t>(std::clamp(std::lround(share * 255.0f), 1l, 255l));

	return resistance;
}

int ChunkAge::GetCorners(const IVec3& in_block, uint32_t in_turns, const std::array<float, 8>& in_shares)
{
	int corners = 0;

	for (int corner = 0; corner < 8; ++corner)
	{
		const int x = corner & 1;
		const int y = (corner >> 1) & 1;
		const int z = corner >> 2;

		const auto limit = static_cast<int>(in_shares[static_cast<size_t>(corner)] * 255.0f);

		if (GetResistance(in_block + IVec3(x, y, z)) > limit)
		{
			continue;
		}

		// As PatternVoxel in SceneTrace.hlsli undoes the turn.
		switch (in_turns)
		{
		case 1:
			corners |= 1 << (z | y << 1 | (1 - x) << 2);
			break;
		case 2:
			corners |= 1 << ((1 - x) | y << 1 | (1 - z) << 2);
			break;
		case 3:
			corners |= 1 << ((1 - z) | y << 1 | x << 2);
			break;
		default:
			corners |= 1 << corner;
			break;
		}
	}

	return corners;
}
}
