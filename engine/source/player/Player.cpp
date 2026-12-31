#include "solar/player/Player.hpp"

#include "player/LocalPlayer.hpp"
#include "solar/core/Assert.hpp"
#include "world/CallContext.hpp"

namespace solar::player
{
	namespace
	{
		LocalPlayer& Player()
		{
			LocalPlayer* const player = world::GetCallContext().player;
			SOLAR_ASSERT(player != nullptr, "A module that makes terrain can do nothing with players");

			return *player;
		}
	}

	Input GetInput()
	{
		return Player().input;
	}

	void SetControlled(world::Entity in_entity)
	{
		Player().controlled = in_entity;
	}

	world::Entity GetControlled()
	{
		return Player().controlled;
	}
}
