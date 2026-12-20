#include "solar/core/Assert.hpp"

// A module's own definition of what a failed assert does, compiled into every module. The engine's
// version stops the whole game, which a module must never be able to do, so this reports the failure
// and then stops only the module. The engine logs where it stopped, and the next good build replaces it
namespace solar::assertion
{
	void Fail(const char* in_condition, const log::Location& in_location, std::string_view in_message)
	{
		log::Write(log::Category::MODULES, log::Level::ERR, in_location, text::Format("Assertion failed: {} - {}", in_condition, in_message));
		__builtin_trap();
	}
}
