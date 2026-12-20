#include "solar/player/Player.hpp"

#include "player/LocalPlayer.hpp"

namespace solar::player
{
	namespace
	{
		Input currentInput;
		world::Entity controlled;
	}

	void SetInput(const Input& in_input)
	{
		currentInput = in_input;
	}

	Input GetInput()
	{
		return currentInput;
	}

	void SetControlled(world::Entity in_entity)
	{
		controlled = in_entity;
	}

	world::Entity GetControlled()
	{
		return controlled;
	}
}
