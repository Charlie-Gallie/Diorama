#pragma once

#include <cmath>

namespace solar
{
	// Moves a value one step along a critically damped spring, which is the quickest way to somewhere without overshooting. It
	// starts and stops gently, and keeps the speed it has when the target changes on the way. Nine tenths of the way takes 3.9
	// divided by the rate, in seconds.
	//
	// Worked out exactly for the time passed, so it moves the same at any frame rate and cannot blow up on a long frame
	template <typename T>
	void StepSpring(T& inout_value, T& inout_speed, const T& in_target, float in_rate, float in_deltaTime)
	{
		const T away = inout_value - in_target;
		const T change = (inout_speed + away * in_rate) * in_deltaTime;
		const float decay = std::exp(-in_rate * in_deltaTime);

		inout_speed = (inout_speed - change * in_rate) * decay;
		inout_value = in_target + (away + change) * decay;
	}
}
