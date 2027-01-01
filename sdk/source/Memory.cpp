#include "solar/core/Log.hpp"
#include "solar/modules/ModuleLimits.hpp"

#include <new>

// Says so when a module runs out of memory, compiled into every module. Without this it would stop with nothing but a
// backtrace, as there are no exceptions to throw
namespace
{
	constexpr uint64_t megabyte = 1024 * 1024;

	[[noreturn]] void StopOutOfMemory()
	{
		// The message may need a little memory of its own, and must not end up back here
		std::set_new_handler(nullptr);

		SOLAR_LOG_ERR(MODULES, "Out of memory. A module may have {} MB, or {} MB if it makes terrain", solar::modules::mostMemory / megabyte, solar::modules::mostGeneratorMemory / megabyte);
		__builtin_trap();
	}

	struct Installer
	{
		Installer() { std::set_new_handler(StopOutOfMemory); }
	};

	// Before the module's own globals, as those may allocate
	[[gnu::init_priority(101)]] Installer installer;
}
