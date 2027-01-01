#include "modules/ModuleRuntime.hpp"

#include "commands/Registry.hpp"
#include "modules/TickTimer.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/CallContext.hpp"
#include "world/WorldState.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_loadso.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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

		class NativeGenerator final : public ModuleGenerator
		{
		public:
			NativeGenerator(GenerateChunkFunc in_function, world::WorldState& in_world, std::shared_ptr<world::GeneratorBuild> in_build) :
				function(in_function),
				world(in_world),
				build(std::move(in_build))
			{
			}

			Error Generate(const world::ChunkCoord& in_coord, std::span<world::BlockEntry> out_blocks) override
			{
				world::GeneratorCall call{ .build = *build, .wanted = in_coord, .blocks = out_blocks };
				world::CallScope scope({ .world = &world, .generator = &call });
				function(in_coord.x, in_coord.y, in_coord.z);

				return Error::NONE;
			}

		private:
			GenerateChunkFunc function = nullptr;
			world::WorldState& world;
			std::shared_ptr<world::GeneratorBuild> build;
		};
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

			// Only to be shown. Nothing is stopped for being slow, as it may be held up in the debugger
			TickTimer timer;

			// For a module that makes terrain, until it is taken. Only ever one, as a library's globals are shared by the whole
			// process and two threads would be using the same ones
			std::unique_ptr<ModuleGenerator> generator;

			world::OwnerId owner = world::engineOwner;
			std::string name;
			std::string fileName;
		};

		// What every module acts on, and as whom is filled in for each call
		world::WorldState* world = nullptr;
		player::LocalPlayer* player = nullptr;
		commands::Registry* commands = nullptr;

		// They call the engine as any other part of it does, so the functions they give it need nothing more
		world::CallContext ContextFor(const Module& in_module) const
		{
			return {
				.world = world,
				.player = player,
				.owner = in_module.owner,
				.commands = commands,
				.package = std::string_view(in_module.name).substr(0, in_module.name.find('/')),
			};
		}

		~State()
		{
			// Before the libraries go, as what their commands do is in them
			for (const std::unique_ptr<Module>& module : modules)
			{
				commands->RemoveAllOf(module->owner);
			}
		}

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

	Error ModuleRuntime::Initialize(world::WorldState& inout_world, player::LocalPlayer& inout_player, commands::Registry& inout_commands)
	{
		state = std::make_unique<State>();
		state->world = &inout_world;
		state->player = &inout_player;
		state->commands = &inout_commands;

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

		// Loading it runs its static constructors, which can call the engine as OnInit can
		module.owner = state->world->entities.AddOwner(module.fileName);
		world::CallScope scope(state->ContextFor(module));

		module.library = SDL_LoadObject(path.c_str());

		if (module.library == nullptr)
		{
			SOLAR_LOG_ERR(MODULES, "Could not load {}: {}", path, SDL_GetError());
			return Error::MODULE_FAILURE;
		}

		// Either may be left out, as with a .wasm. SDL logs nothing for a missing one, so it is not an error
		const EntryFunc onInit = reinterpret_cast<EntryFunc>(SDL_LoadFunction(module.library, "OnInit"));
		module.onTick = reinterpret_cast<EntryFunc>(SDL_LoadFunction(module.library, "OnTick"));
		const GenerateChunkFunc onGenerateChunk = reinterpret_cast<GenerateChunkFunc>(SDL_LoadFunction(module.library, "OnGenerateChunk"));

		const auto build = std::make_shared<world::GeneratorBuild>();
		build->name = module.fileName;

		world::CallContext context = state->ContextFor(module);
		world::GeneratorCall call{ .build = *build };

		if (onGenerateChunk != nullptr)
		{
			if (module.onTick != nullptr)
			{
				SOLAR_LOG_ERR(MODULES, "{} has both OnGenerateChunk and OnTick. A module that makes terrain runs beside the game rather than in it, so move OnTick to another module", module.fileName);
				module.onTick = nullptr;
				return Error::INVALID_DATA;
			}

			context = { .world = state->world, .generator = &call };
			module.generator = std::make_unique<NativeGenerator>(onGenerateChunk, *state->world, build);
		}

		if (onInit != nullptr)
		{
			world::CallScope initScope(context);
			onInit();
		}

		state->commands->ReportShared(module.owner);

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
				world::CallScope scope(state->ContextFor(*module));
				const auto started = std::chrono::steady_clock::now();
				module->onTick();
				module->timer.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
			}
		}
	}

	std::vector<std::unique_ptr<ModuleGenerator>> ModuleRuntime::TakeGenerators(std::string_view in_module)
	{
		SOLAR_ASSERT(state != nullptr, "TakeGenerators called before Initialize");

		State::Module* const module = state->Find(in_module);
		std::vector<std::unique_ptr<ModuleGenerator>> generators;

		if (module != nullptr && module->generator != nullptr)
		{
			generators.push_back(std::move(module->generator));
		}

		return generators;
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
			.tickMilliseconds = module.timer.GetAverage(),
		};
	}
}
