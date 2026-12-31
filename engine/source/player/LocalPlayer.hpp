#pragma once

#include "solar/player/Player.hpp"

namespace solar::player
{
	// The one player there is until others can join, which the functions in solar/player/Player.hpp are about
	struct LocalPlayer
	{
		// What it asks for in the coming tick
		Input input;

		world::Entity controlled;
	};
}
