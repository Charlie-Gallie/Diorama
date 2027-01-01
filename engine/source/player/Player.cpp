#include "solar/player/Player.hpp"

#include <cstddef>
#include <vector>

#include "player/LocalPlayer.hpp"
#include "solar/core/Assert.hpp"
#include "world/BlockTypes.hpp"
#include "world/CallContext.hpp"
#include "world/WorldState.hpp"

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

int32_t GetActionCount()
{
	return static_cast<int32_t>(Player().actions.size());
}

Action GetAction(int32_t in_index)
{
	const std::vector<Action>& actions = Player().actions;

	if (in_index < 0 || static_cast<size_t>(in_index) >= actions.size())
	{
		return {};
	}

	return actions[static_cast<size_t>(in_index)];
}

void SetHeldBlock(world::BlockEntry in_block)
{
	LocalPlayer& player = Player();

	if (world::GetCallContext().world->terrain.GetBlockTypes().Has(in_block))
	{
		player.held = in_block;
	}
}

world::BlockEntry GetHeldBlock()
{
	return Player().held;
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
