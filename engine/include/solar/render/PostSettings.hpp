#pragma once

namespace solar
{
	// Applied to the finished scene in the present pass. Grading, tilt-shift and height haze were tried here
	// too and dropped, so the picture is otherwise shown as it was drawn
	struct PostSettings
	{
		// Darkens the corners by this much
		bool vignette = true;
		float vignetteStrength = 0.2f;
	};
}
