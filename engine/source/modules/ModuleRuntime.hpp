#pragma once

#include "modules/ModuleBuilder.hpp"
#include "solar/core/Error.hpp"

#include <memory>

namespace solar::world
{
	class EntityStore;
}

namespace solar
{
	// Runs game code compiled to WebAssembly. A module can only touch its own memory and the
	// engine functions it is given, so a broken or hostile one cannot reach anything else.
	//
	// Holds one module for now, and swaps in a new build whenever its file changes. Wasmtime is
	// kept behind State so it never appears outside ModuleRuntime.cpp.
	//
	// The native setup, for debugging modules in Visual Studio, builds ModuleRuntimeNative.cpp instead,
	// which loads each module as a native library with no sandbox and no reloading
	class ModuleRuntime
	{
	public:
		ModuleRuntime();
		~ModuleRuntime();

		ModuleRuntime(const ModuleRuntime&) = delete;
		ModuleRuntime& operator=(const ModuleRuntime&) = delete;

		// Modules spawn into in_entities, which has to outlive this
		[[nodiscard]] Error Initialize(world::EntityStore& inout_entities);

		// Loads a module by name, such as "base/sponge" for sponge.wasm in the base package. One that fails to load is reported
		// and then watched, so the next good build loads by itself without restarting
		[[nodiscard]] Error Load(const char* in_name);

		// Calls the module's OnTick, then reloads it if its file has changed
		void Tick();

	private:
		struct State;
		std::unique_ptr<State> state;

#if SOLAR_MODULE_REBUILD_ENABLED
		ModuleBuilder builder;
#endif
	};
}
