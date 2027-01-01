#include "Functions.hpp"

#include "solar/Module.hpp"
#include "solar/core/Assert.hpp"

#include <deque>
#include <utility>
#include <vector>

// How the engine calls a function a module gave it, compiled into every module. A module can export functions but not
// whatever it makes as it runs, so it exports these two, which find the right one
namespace solar::modules
{
	namespace
	{
		// Made when first used, as a module's own globals may already need it. Adding to a deque leaves the rest where they are,
		// so a function can add another while it runs
		std::deque<Function>& GetFunctions()
		{
			static std::deque<Function> functions;
			return functions;
		}

		// What the engine is about to call one with
		std::vector<uint8_t> incoming;
	}

	ModuleFunction KeepFunction(Function in_function)
	{
		std::deque<Function>& functions = GetFunctions();
		functions.push_back(std::move(in_function));

		return { static_cast<uint32_t>(functions.size() - 1) };
	}
}

extern "C"
{
	// Makes room for so many bytes and says where it is, for the engine to fill
	SOLAR_MODULE_EXPORT(SolarMakeRoom)
	uint32_t SolarMakeRoom(uint32_t in_bytes)
	{
		solar::modules::incoming.resize(in_bytes);
		return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(solar::modules::incoming.data()));
	}

	// Calls a function with them
	SOLAR_MODULE_EXPORT(SolarCallFunction)
	void SolarCallFunction(uint32_t in_number)
	{
		// Taken out first, as the function may do something that has the engine call another
		const std::vector<uint8_t> values = std::exchange(solar::modules::incoming, {});

		std::deque<solar::modules::Function>& functions = solar::modules::GetFunctions();
		SOLAR_ASSERT(in_number < functions.size(), "The engine called function {} of {}", in_number, functions.size());

		functions[in_number](values);
	}
}
