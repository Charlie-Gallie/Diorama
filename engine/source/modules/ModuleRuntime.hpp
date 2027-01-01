#pragma once

#include "modules/ModuleBuilder.hpp"
#include "modules/ModuleGenerator.hpp"
#include "solar/core/Error.hpp"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace solar::commands
{
	class Registry;
}

namespace solar::player
{
	struct LocalPlayer;
}

namespace solar::world
{
	struct WorldState;
}

namespace solar
{
	// Runs game code compiled to WebAssembly. A module can only touch its own memory and the
	// engine functions it is given, so a broken or hostile one cannot reach anything else.
	//
	// Each module has its own memory and is swapped for a new build whenever its file changes, without
	// disturbing the others. Wasmtime is kept behind State so it never appears outside ModuleRuntime.cpp.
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

		// Modules act on this world and this player and add their commands to these, all of which have to outlive this
		[[nodiscard]] Error Initialize(world::WorldState& inout_world, player::LocalPlayer& inout_player, commands::Registry& inout_commands);

		// Loads a module by name, such as "base/sponge" for sponge.wasm in the base package. One that fails to load is reported
		// and then watched, so the next good build loads by itself without restarting
		[[nodiscard]] Error Load(const char* in_name);

		// Calls every module's OnTick in the order they were loaded, then reloads any whose file has changed
		void Tick();

		// Hands over the copies of a module's latest build that answer OnGenerateChunk, to use on a thread each. A module that
		// has that function is only ever used this way, and has no OnTick. None if it has not started, does not make terrain
		// or they have been taken already
		[[nodiscard]] std::vector<std::unique_ptr<ModuleGenerator>> TakeGenerators(std::string_view in_module);

		// How many builds of a module have started, so a caller can tell when it has been replaced. 0
		// until one has
		uint64_t GetBuildCount(std::string_view in_module) const;

		struct ModuleStatus
		{
			std::string_view name;
			bool isRunning = false;
			uint64_t buildCount = 0;

			// What its OnTick takes lately. 0 for a module that makes terrain, as that does not hold up a tick
			double tickMilliseconds = 0.0;

			// In bytes. For a module that makes terrain it is the copy with the most. 0 for a native module, which shares the
			// game's own
			uint64_t memory = 0;
		};

		// Every module asked for, in load order, for showing what is running. The name lives as long as
		// the runtime does
		int GetModuleCount() const;
		ModuleStatus GetModuleStatus(int in_index) const;

	private:
		struct State;
		std::unique_ptr<State> state;

#if SOLAR_MODULE_REBUILD_ENABLED
		ModuleBuilder builder;
#endif
	};
}
