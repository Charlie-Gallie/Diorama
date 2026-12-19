#pragma once

#include <cmath>

namespace solar
{
	// A rotation, as a unit quaternion. The default is no rotation at all.
	//
	// Our own plain struct rather than glm's, for the same reasons as DVec3. Rotations are about axes
	// through the origin by the right-hand rule, so a positive yaw turns +x towards -z, the same way the
	// renderer turns an instance
	struct Quat
	{
		float x = 0.0f;
		float y = 0.0f;
		float z = 0.0f;
		float w = 1.0f;

		bool operator==(const Quat&) const = default;

		// A turn about the vertical axis, in radians
		static Quat FromYaw(float in_radians)
		{
			const float half = in_radians * 0.5f;
			return { 0.0f, std::sin(half), 0.0f, std::cos(half) };
		}

		// How far this turns about the vertical axis, ignoring any pitch or roll. Written so the
		// quaternion's length cancels out, which means one that has drifted slightly from unit length
		// still gives the right answer
		float GetYaw() const
		{
			return std::atan2(2.0f * (x * z + w * y), w * w - x * x - y * y + z * z);
		}
	};

	// Applies the right rotation first, then the left
	constexpr Quat operator*(const Quat& in_a, const Quat& in_b)
	{
		return {
			in_a.w * in_b.x + in_a.x * in_b.w + in_a.y * in_b.z - in_a.z * in_b.y,
			in_a.w * in_b.y - in_a.x * in_b.z + in_a.y * in_b.w + in_a.z * in_b.x,
			in_a.w * in_b.z + in_a.x * in_b.y - in_a.y * in_b.x + in_a.z * in_b.w,
			in_a.w * in_b.w - in_a.x * in_b.x - in_a.y * in_b.y - in_a.z * in_b.z,
		};
	}

	inline Quat Normalise(const Quat& in_quat)
	{
		const float length = std::sqrt(in_quat.x * in_quat.x + in_quat.y * in_quat.y + in_quat.z * in_quat.z + in_quat.w * in_quat.w);

		if (length <= 0.0f)
		{
			return {};
		}

		return { in_quat.x / length, in_quat.y / length, in_quat.z / length, in_quat.w / length };
	}

	// Blends between two rotations the short way round. Not constant speed like a slerp, but between
	// two ticks the angle is small enough that the difference cannot be seen
	inline Quat Nlerp(const Quat& in_from, const Quat& in_to, float in_amount)
	{
		// q and -q are the same rotation, and blending towards the wrong one goes the long way round
		const float dot = in_from.x * in_to.x + in_from.y * in_to.y + in_from.z * in_to.z + in_from.w * in_to.w;
		const float sign = dot < 0.0f ? -1.0f : 1.0f;

		return Normalise({
			in_from.x + (in_to.x * sign - in_from.x) * in_amount,
			in_from.y + (in_to.y * sign - in_from.y) * in_amount,
			in_from.z + (in_to.z * sign - in_from.z) * in_amount,
			in_from.w + (in_to.w * sign - in_from.w) * in_amount,
		});
	}
}
