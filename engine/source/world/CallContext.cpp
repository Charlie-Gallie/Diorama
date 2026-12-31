#include "world/CallContext.hpp"

#include "solar/core/Assert.hpp"

namespace solar::world
{
	namespace
	{
		// One for each thread, so a server can tick on its own thread while a client in the same process
		// runs its modules on another
		thread_local CallContext current;
	}

	CallScope::CallScope(const CallContext& in_context) :
		previous(current)
	{
		current = in_context;
	}

	CallScope::~CallScope()
	{
		current = previous;
	}

	const CallContext& GetCallContext()
	{
		SOLAR_ASSERT(current.world != nullptr && current.player != nullptr, "A module API function was called outside any world");
		return current;
	}
}
