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

		// How much of the frames before is kept in each one, which settles detail finer than a pixel. Higher is
		// steadier, and softer while the camera moves. Zero is off
		float frameBlending = 0.8f;

		// How many lines the scene is drawn at before it is scaled up to the window, or as many as the window has if that is
		// fewer. The time it takes to draw goes up with the square of this. At 720 and the usual zoom a voxel is about a pixel, and
		// this is a little under that as a compromise, since much fewer lose the finest detail
		int sceneLines = 660;
	};
}
