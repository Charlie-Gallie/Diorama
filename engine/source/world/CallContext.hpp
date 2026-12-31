#pragma once

#include "world/EntityStore.hpp"

namespace solar::player
{
	struct LocalPlayer;
}

namespace solar::world
{
	struct WorldState;

	// What the functions in the module API act on. Game code never says which world it means or which
	// module it is, so whoever calls into it says so here first. That is also why a module cannot act on
	// another side's world or claim to be another module
	struct CallContext
	{
		WorldState* world = nullptr;
		player::LocalPlayer* player = nullptr;
		OwnerId owner = engineOwner;
	};

	// Whatever this thread runs while one of these exists acts on in_context
	class CallScope
	{
	public:
		explicit CallScope(const CallContext& in_context);
		~CallScope();

		CallScope(const CallScope&) = delete;
		CallScope& operator=(const CallScope&) = delete;

	private:
		CallContext previous;
	};

	// Asserts that there is one
	const CallContext& GetCallContext();
}
