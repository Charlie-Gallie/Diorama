#pragma once

namespace solar
{
	// A position in the world. Doubles because a float cannot place things on the 2.5 cm voxel grid
	// beyond about 260 km, and the world has no edge. Our own plain struct rather than glm's, so it
	// crosses into modules as it is and keeps glm out of everything a module includes
	struct DVec3
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;

		bool operator==(const DVec3&) const = default;
	};

	constexpr DVec3 operator+(const DVec3& in_a, const DVec3& in_b)
	{
		return { in_a.x + in_b.x, in_a.y + in_b.y, in_a.z + in_b.z };
	}

	constexpr DVec3 operator-(const DVec3& in_a, const DVec3& in_b)
	{
		return { in_a.x - in_b.x, in_a.y - in_b.y, in_a.z - in_b.z };
	}

	constexpr DVec3 operator*(const DVec3& in_vector, double in_scale)
	{
		return { in_vector.x * in_scale, in_vector.y * in_scale, in_vector.z * in_scale };
	}

	constexpr DVec3 Lerp(const DVec3& in_from, const DVec3& in_to, double in_amount)
	{
		return in_from + (in_to - in_from) * in_amount;
	}
}
