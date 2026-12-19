#pragma once

#include "solar/core/Error.hpp"

#include <memory>

namespace solar
{
	// Runs game code compiled to WebAssembly. A module can only touch its own memory and the
	// engine functions it is given, so a broken or hostile one cannot reach anything else.
	//
	// Holds one module for now, and swaps in a new build whenever its file changes. Wasmtime is
	// kept behind WasmtimeState so it never appears outside ModuleRuntime.cpp
	class ModuleRuntime
	{
	public:
		ModuleRuntime();
		~ModuleRuntime();

		ModuleRuntime(const ModuleRuntime&) = delete;
		ModuleRuntime& operator=(const ModuleRuntime&) = delete;

		[[nodiscard]] Error Initialize();

		// A module that fails to load is reported and then watched, so the next good build loads
		// by itself without restarting
		[[nodiscard]] Error Load(const char* in_path);

		// Calls the module's OnTick, then reloads it if its file has changed
		void Tick();

	private:
		struct WasmtimeState;
		std::unique_ptr<WasmtimeState> state;
	};
}
