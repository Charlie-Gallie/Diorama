#pragma once

#include <cstdint>

namespace solar::modules
{
	// A function a module has given the engine to call later. A module's own pointers mean nothing outside it, so it keeps the
	// function and hands over this number instead. The SDK does both, in sdk/source/Functions.cpp
	struct ModuleFunction
	{
		uint32_t number = 0;
	};
}
