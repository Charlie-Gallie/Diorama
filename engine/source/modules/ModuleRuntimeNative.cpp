#include "modules/ModuleRuntime.hpp"

#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/EntityStore.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>

#include <string>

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
	}

	struct ModuleRuntime::State
	{
		State() = default;

		~State()
		{
			if (library != nullptr)
			{
				SDL_UnloadObject(library);
			}
		}

		State(const State&) = delete;
		State& operator=(const State&) = delete;

		world::EntityStore* entities = nullptr;

		SDL_SharedObject* library = nullptr;
		EntryFunc onTick = nullptr;
		world::OwnerId owner = world::engineOwner;
		std::string fileName;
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
		SOLAR_ASSERT(state->library == nullptr, "Only one module is supported so far");

		// The build puts them beside the executable, in a folder per package as with .wasm files
		state->fileName = std::string(in_name) + SOLAR_NATIVE_MODULE_SUFFIX;

		const char* basePath = SDL_GetBasePath();

		if (basePath == nullptr)
		{
			SOLAR_LOG_ERR(MODULES, "Could not find where the game is running from: {}", SDL_GetError());
			return Error::MODULE_FAILURE;
		}

		const std::string path = std::string(basePath) + "game/" + state->fileName;

		state->library = SDL_LoadObject(path.c_str());

		if (state->library == nullptr)
		{
			SOLAR_LOG_ERR(MODULES, "Could not load {}: {}", path, SDL_GetError());
			return Error::MODULE_FAILURE;
		}

		// Either may be left out, as with a .wasm. SDL logs nothing for a missing one, so it is not an error
		const EntryFunc onInit = reinterpret_cast<EntryFunc>(SDL_LoadFunction(state->library, "OnInit"));
		state->onTick = reinterpret_cast<EntryFunc>(SDL_LoadFunction(state->library, "OnTick"));
		state->owner = state->entities->AddOwner(state->fileName);

		if (onInit != nullptr)
		{
			world::OwnerScope scope(state->owner);
			onInit();
		}

		SOLAR_LOG_INFO(MODULES, "Started {} natively, with no sandbox", state->fileName);

		return Error::NONE;
	}

	void ModuleRuntime::Tick()
	{
		SOLAR_ASSERT(state != nullptr, "Tick called before Initialize");

		if (state->onTick != nullptr)
		{
			world::OwnerScope scope(state->owner);
			state->onTick();
		}
	}
}
