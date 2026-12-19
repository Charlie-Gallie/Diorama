#include "solar/Module.hpp"
#include "solar/core/Log.hpp"

namespace
{
	// Lives in the module's own memory, so it starts again from zero whenever the module is rebuilt
	// and reloaded. Anything that has to survive a reload belongs in the engine instead
	int ticks = 0;
}

void OnInit()
{
	SOLAR_LOG_INFO(MODULES, "Hello from a module");
}

void OnTick()
{
	++ticks;

	if (ticks % 60 == 0)
	{
		SOLAR_LOG_INFO(MODULES, "Running for {} seconds", ticks / 60);
	}
}
