#include "modules/ModuleRuntime.hpp"

#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/EntityStore.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Modules built as native libraries rather than WebAssembly, so the debugger can step through them like
// any other code. For development only: a native module has no sandbox and can do anything the game can,
// which is why the native setup cannot build Shipping
#if SOLAR_SHIPPING
	#error "Native modules are for debugging and must never ship"
#endif

namespace solar
{
	namespace
	{
		using EntryFunc = void (*)();
		using GenerateChunkFunc = void (*)(int64_t, int64_t, int64_t);
	}

	struct ModuleRuntime::State
	{
		// One loaded library, unloaded when it goes
		struct Module
		{
			Module() = default;

			~Module()
			{
				if (library != nullptr)
				{
					SDL_UnloadObject(library);
				}
			}

			Module(const Module&) = delete;
			Module& operator=(const Module&) = delete;

			SDL_SharedObject* library = nullptr;
			EntryFunc onTick = nullptr;
			GenerateChunkFunc onGenerateChunk = nullptr;
			world::OwnerId owner = world::engineOwner;
			std::string name;
			std::string fileName;
		};

		world::EntityStore* entities = nullptr;

		// Behind pointers so a module stays where it is as more are loaded
		std::vector<std::unique_ptr<Module>> modules;

		Module* Find(std::string_view in_name) const
		{
			for (const std::unique_ptr<Module>& module : modules)
			{
				if (module->name == in_name)
				{
					return module.get();
				}
			}

			return nullptr;
		}
	};

	ModuleRuntime::ModuleRuntime() = default;
	ModuleRuntime::~ModuleRuntime() = default;

	Error ModuleRuntime::Initialize(world::EntityStore& inout_entities)
	{
		state = std::make_unique<State>();
		state->entities = &inout_entities;

		return Error::NONE;
	}

	Error ModuleRuntime::Load(const char* in_name)
	{
		SOLAR_ASSERT(state != nullptr, "Load called before Initialize");

		State::Module& module = *state->modules.emplace_back(std::make_unique<State::Module>());

		// The build puts them beside the executable, in a folder per package as with .wasm files
		module.name = in_name;
		module.fileName = module.name + SOLAR_NATIVE_MODULE_SUFFIX;

		const char* basePath = SDL_GetBasePath();

		if (basePath == nullptr)
		{
			SOLAR_LOG_ERR(MODULES, "Could not find where the game is running from: {}", SDL_GetError());
			return Error::MODULE_FAILURE;
		}

		const std::string path = std::string(basePath) + "game/" + module.fileName;

		module.library = SDL_LoadObject(path.c_str());

		if (module.library == nullptr)
		{
			SOLAR_LOG_ERR(MODULES, "Could not load {}: {}", path, SDL_GetError());
			return Error::MODULE_FAILURE;
		}

		// Either may be left out, as with a .wasm. SDL logs nothing for a missing one, so it is not an error
		const EntryFunc onInit = reinterpret_cast<EntryFunc>(SDL_LoadFunction(module.library, "OnInit"));
		module.onTick = reinterpret_cast<EntryFunc>(SDL_LoadFunction(module.library, "OnTick"));
		module.onGenerateChunk = reinterpret_cast<GenerateChunkFunc>(SDL_LoadFunction(module.library, "OnGenerateChunk"));
		module.owner = state->entities->AddOwner(module.fileName);

		if (onInit != nullptr)
		{
			world::OwnerScope scope(module.owner);
			onInit();
		}

		SOLAR_LOG_INFO(MODULES, "Started {} natively, with no sandbox", module.fileName);

		return Error::NONE;
	}

	void ModuleRuntime::Tick()
	{
		SOLAR_ASSERT(state != nullptr, "Tick called before Initialize");

		for (const std::unique_ptr<State::Module>& module : state->modules)
		{
			if (module->onTick != nullptr)
			{
				world::OwnerScope scope(module->owner);
				module->onTick();
			}
		}
	}

	Error ModuleRuntime::GenerateChunk(std::string_view in_module, const world::ChunkCoord& in_coord)
	{
		SOLAR_ASSERT(state != nullptr, "GenerateChunk called before Initialize");

		State::Module* module = state->Find(in_module);

		if (module == nullptr || module->onGenerateChunk == nullptr)
		{
			return Error::MODULE_FAILURE;
		}

		world::OwnerScope scope(module->owner);
		module->onGenerateChunk(in_coord.x, in_coord.y, in_coord.z);

		return Error::NONE;
	}

	uint64_t ModuleRuntime::GetBuildCount(std::string_view in_module) const
	{
		SOLAR_ASSERT(state != nullptr, "GetBuildCount called before Initialize");

		// A native module is never rebuilt while the game runs, so a loaded one is always its first build
		const State::Module* module = state->Find(in_module);

		return module != nullptr && module->library != nullptr ? 1 : 0;
	}

	int ModuleRuntime::GetModuleCount() const
	{
		return state != nullptr ? static_cast<int>(state->modules.size()) : 0;
	}

	ModuleRuntime::ModuleStatus ModuleRuntime::GetModuleStatus(int in_index) const
	{
		if (in_index < 0 || in_index >= GetModuleCount())
		{
			return {};
		}

		const State::Module& module = *state->modules[static_cast<size_t>(in_index)];

		return {
			.name = module.name,
			.isRunning = module.library != nullptr,
			.buildCount = module.library != nullptr ? 1u : 0u,
		};
	}
}
