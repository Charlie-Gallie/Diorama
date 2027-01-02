#pragma once

namespace solar
{
// What is needed before anything can be drawn.
struct StartSettings
{
	// Whether the game filled the screen when it was last played.
	bool isFullscreen = false;

	// Whether the graphics driver checks every call, which finds mistakes in the renderer but slows the game down.
	// Only takes effect at the next start, and never in Shipping.
	bool isGpuChecked = false;
};
}
