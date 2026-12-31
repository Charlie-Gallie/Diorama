#include "solar/player/Player.hpp"

#include "player/LocalPlayer.hpp"
#include "world/CallContext.hpp"

namespace solar::player
{
	Input GetInput()
	{
		return world::GetCallContext().player->input;
	}

	void SetControlled(world::Entity in_entity)
	{
		world::GetCallContext().player->controlled = in_entity;
	}

	world::Entity GetControlled()
	{
		return world::GetCallContext().player->controlled;
	}
}
