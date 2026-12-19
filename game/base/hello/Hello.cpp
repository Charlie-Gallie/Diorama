#include "solar/Module.hpp"

namespace
{
	// Lives in the module's own memory, so it starts again from zero whenever the module is rebuilt
	// and reloaded. Anything that has to survive a reload belongs in the engine instead
	int ticks = 0;
}

void OnInit()
{
	solar::log::Info("Hello from a module");
}

void OnTick()
{
	++ticks;

	if (ticks % 60 == 0)
	{
		solar::log::Info("Running for {} seconds", ticks / 60);
	}
}
