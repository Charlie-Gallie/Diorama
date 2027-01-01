#pragma once

#include "solar/modules/ModuleFunction.hpp"

#include <cstdint>
#include <span>

namespace solar::modules
{
	// Calls the functions a module has given the engine, whichever they are for. What they are given is bytes, and both sides
	// have to agree on what is in them
	class ModuleFunctions
	{
	public:
		virtual ~ModuleFunctions() = default;

		// Once it has, none of its functions can be called until a new build starts
		virtual bool HasStopped() const = 0;

		// Acts on whatever the caller's context does. False if it was not done, either because the module had stopped or because this
		// stopped it, which has been logged
		[[nodiscard]] virtual bool Call(ModuleFunction in_function, std::span<const uint8_t> in_values) = 0;
	};
}
