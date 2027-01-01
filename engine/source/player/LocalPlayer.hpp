#pragma once

#include <vector>

#include "solar/player/Player.hpp"
#include "solar/world/Block.hpp"

namespace solar::player
{
// The one player there is until others can join, which the functions in solar/player/Player.hpp are about
struct LocalPlayer
{
	// What it asks for in the coming tick
	Input input;

	// What it has done since the last tick.
	std::vector<Action> actions;

	// Here rather than in the module that sets it, so that it outlasts a rebuild of that module.
	world::BlockEntry held;

	world::Entity controlled;
};
}
