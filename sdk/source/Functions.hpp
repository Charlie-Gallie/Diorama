#pragma once

#include "solar/modules/ModuleFunction.hpp"

#include <cstdint>
#include <functional>
#include <span>

namespace solar::modules
{
	// Gets bytes that are only there for the call
	using Function = std::function<void(std::span<const uint8_t>)>;

	// Keeps a function for as long as the module runs, so that the engine can call it
	ModuleFunction KeepFunction(Function in_function);
}
