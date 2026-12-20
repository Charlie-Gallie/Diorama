#pragma once

#include "solar/player/Player.hpp"

namespace solar::player
{
	// What the client sampled for the coming tick, which GetInput returns until the next one
	void SetInput(const Input& in_input);
}
