#pragma once

namespace solar::commands
{
	// Adds the command that calls any function in the module API,
	// as in call world::SetModel this base:menger.
	// Restricted to the owner, because it can do whatever a module can.
	void AddCall();
}
