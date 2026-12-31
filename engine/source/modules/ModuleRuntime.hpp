#pragma once

#include "modules/ModuleBuilder.hpp"
#include "solar/core/Error.hpp"
#include "solar/world/Block.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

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

		// Modules act on this world and this player, which have to outlive this
		[[nodiscard]] Error Initialize(world::WorldState& inout_world, player::LocalPlayer& inout_player);

		// Loads a module by name, such as "base/sponge" for sponge.wasm in the base package. One that fails to load is reported
		// and then watched, so the next good build loads by itself without restarting
		[[nodiscard]] Error Load(const char* in_name);

		// Calls every module's OnTick in the order they were loaded, then reloads any whose file has changed
		void Tick();

		// Asks a module for one chunk of terrain through its OnGenerateChunk. Fails if the module is not
		// running, does not generate, or stops while generating
		[[nodiscard]] Error GenerateChunk(std::string_view in_module, const world::ChunkCoord& in_coord);

		// How many builds of a module have started, so a caller can tell when it has been replaced. 0
		// until one has
		uint64_t GetBuildCount(std::string_view in_module) const;

		struct ModuleStatus
		{
			std::string_view name;
			bool isRunning = false;
			uint64_t buildCount = 0;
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
