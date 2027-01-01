#include "modules/ModuleRuntime.hpp"

#include "commands/Registry.hpp"
#include "core/LogMute.hpp"
#include "modules/ModuleApi.hpp"
#include "modules/ModuleFunctions.hpp"
#include "modules/TickTimer.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/modules/ModuleLimits.hpp"
#include "solar/text/Format.hpp"
#include "world/CallContext.hpp"
#include "world/WorldState.hpp"

#include <SDL3/SDL_stdinc.h>
#include <wasmtime.hh>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace solar
{
	namespace
	{
		// About four times a second at 60 ticks a second. Often enough that a rebuild feels immediate,
		// rarely enough that asking the OS never matters
		constexpr int ticksBetweenPolls = 15;

		// What the engine calls in a module. None of those a module may define returns anything
		template <typename... Params>
		using ExportFunc = wasmtime::TypedFunc<std::tuple<Params...>, std::monostate>;

		using LifecycleFunc = ExportFunc<>;
		using GenerateChunkFunc = ExportFunc<int64_t, int64_t, int64_t>;

		// The SDK's, for calling a function the module gave the engine
		using MakeRoomFunc = wasmtime::TypedFunc<std::tuple<uint32_t>, uint32_t>;
		using CallFunctionFunc = ExportFunc<uint32_t>;

		// How often a background thread moves Wasmtime's clock on, and how many of those steps one call
		// into a module may take. A module stuck in a loop is stopped after about a second instead of
		// hanging the game. Wasmtime checks the clock at function entries and loop ends, which costs a
		// few percent of a module's speed
		constexpr std::chrono::milliseconds epochInterval{ 10 };
		constexpr uint64_t epochsPerCall = modules::mostCallMilliseconds / static_cast<uint64_t>(epochInterval.count());

		// The rest of what a module could fill memory with. A table is a list of functions, and the largest of our modules has
		// a few hundred in it
		constexpr int64_t mostTableEntries = 100'000;
		constexpr int64_t mostTables = 4;

		wasmtime::Config MakeConfig()
		{
			// Wasmtime only reports a stopped module's file and line when this is set, and its C API has no
			// other switch for it. Read once as the config is made, which is why it is set here. One the
			// user set already is left alone
			SDL_setenv_unsafe("WASMTIME_BACKTRACE_DETAILS", "1", 0);

			wasmtime::Config config;
			config.epoch_interruption(true);

			// Objects the engine looks after for a module, as languages like Java want. They would live outside its memory, and so
			// outside its limit
			config.wasm_gc(false);
			return config;
		}

		// Gives the next call into a module its time limit, counted from now
		void StartCallTimer(wasmtime::Store::Context in_context)
		{
			wasmtime_context_set_epoch_deadline(in_context.capi(), epochsPerCall);
		}

		// Running out of time is reported in words, since Wasmtime only calls it an interrupt
		std::string DescribeFailure(const wasmtime::TrapError& in_error)
		{
			const wasmtime::Trap* trap = std::get_if<wasmtime::Trap>(&in_error.data);

			if (trap != nullptr && trap->code() == WASMTIME_TRAP_CODE_INTERRUPT)
			{
				return text::Format(
					"it ran for more than {} ms without returning. {}",
					modules::mostCallMilliseconds,
					in_error.message()
				);
			}

			return in_error.message();
		}

		// How many copies of a module that makes terrain there are, which is how many threads do. Drawing and the simulation
		// need the rest of the machine
		int GetGeneratorCount()
		{
			return std::clamp(static_cast<int>(std::thread::hardware_concurrency()) / 3, 1, 4);
		}

		// One started copy of a module. A store owns its memory and everything it made, so replacing it whole is what gives
		// a rebuilt module a clean start
		struct Running
		{
			wasmtime::Store store;
			std::optional<LifecycleFunc> onTick;
			std::optional<GenerateChunkFunc> onGenerateChunk;
			std::optional<MakeRoomFunc> makeRoom;
			std::optional<CallFunctionFunc> callFunction;
			std::optional<wasmtime::Memory> memory;

			// In bytes. It only ever grows
			uint64_t GetMemory() { return memory.has_value() ? memory->data(store.context()).size() : 0; }

			// Calls a function it gave the engine. What went wrong, if anything did
			std::optional<std::string> CallFunction(modules::ModuleFunction in_function, std::span<const uint8_t> in_values)
			{
				if (makeRoom.has_value() == false || callFunction.has_value() == false || memory.has_value() == false)
				{
					return "it gave the engine a function, but was not built with the SDK that lets it be called";
				}

				StartCallTimer(store.context());
				auto made = makeRoom->call(store.context(), { static_cast<uint32_t>(in_values.size()) });

				if (!made)
				{
					return DescribeFailure(made.err());
				}

				// Only looked at now, as making room may have moved it. Where to put them is the module's word, so it is checked
				const wasmtime::Span<uint8_t> bytes = memory->data(store.context());
				const size_t address = made.ok();

				if (address > bytes.size() || in_values.size() > bytes.size() - address)
				{
					return "it asked for values to be put outside of its memory";
				}

				std::copy(in_values.begin(), in_values.end(), bytes.data() + address);

				auto called = callFunction->call(store.context(), { in_function.number });
				return called ? std::nullopt : std::optional(DescribeFailure(called.err()));
			}
		};

		class WasmGenerator final : public ModuleGenerator
		{
		public:
			WasmGenerator(Running in_running, world::WorldState& in_world, std::shared_ptr<world::GeneratorBuild> in_build) :
				running(std::move(in_running)),
				world(in_world),
				build(std::move(in_build))
			{
				NoteMemory();
			}

			Error Generate(const world::ChunkCoord& in_coord, std::span<world::BlockEntry> out_blocks) override
			{
				if (build->hasStopped)
				{
					return Error::MODULE_FAILURE;
				}

				world::GeneratorCall call{ .build = *build, .wanted = in_coord, .blocks = out_blocks };
				world::CallScope scope({ .world = &world, .generator = &call });

				StartCallTimer(running.store.context());
				auto called = running.onGenerateChunk->call(running.store.context(), { in_coord.x, in_coord.y, in_coord.z });
				NoteMemory();

				if (called)
				{
					return Error::NONE;
				}

				// The next build that starts replaces it, as with any other module
				if (build->hasStopped.exchange(true) == false)
				{
					SOLAR_LOG_ERR(MODULES, "{} stopped generating chunk {} {} {}: {}", build->name, in_coord.x, in_coord.y, in_coord.z, DescribeFailure(called.err()));
				}

				return Error::MODULE_FAILURE;
			}

		private:
			void NoteMemory()
			{
				const uint64_t memory = running.GetMemory();
				uint64_t most = build->memory;

				while (memory > most && build->memory.compare_exchange_weak(most, memory) == false)
				{
				}
			}

			Running running;
			world::WorldState& world;
			std::shared_ptr<world::GeneratorBuild> build;
		};
	}

	struct ModuleRuntime::State
	{
		// Compiles modules to native code. Declared first so it is destroyed last
		wasmtime::Engine engine{ MakeConfig() };

		// The engine functions a module may import, shared by every module and every reload
		wasmtime::Linker linker{ engine };

		// What every module acts on, and as whom is filled in for each call
		world::WorldState* world = nullptr;
		player::LocalPlayer* player = nullptr;
		commands::Registry* commands = nullptr;

		// One loaded module, and the file it is watched through
		struct Module final : modules::ModuleFunctions
		{
			bool HasStopped() const override { return isStopped || running.has_value() == false; }

			bool Call(modules::ModuleFunction in_function, std::span<const uint8_t> in_values) override
			{
				if (HasStopped())
				{
					return false;
				}

				world::CallContext context = world::GetCallContext();
				context.functions = this;
				const world::CallScope scope(context);

				const std::optional<std::string> problem = running->CallFunction(in_function, in_values);

				if (problem.has_value())
				{
					SOLAR_LOG_ERR(MODULES, "{} stopped: {}", fileName, *problem);
					isStopped = true;
				}

				return problem.has_value() == false;
			}

			std::optional<Running> running;

			// Owns what this build spawned. A rebuild is a new owner, so its entities and the old build's can be told apart
			world::OwnerId owner = world::engineOwner;

			// Instead of running, for a module that makes terrain. The copies are here until they are taken
			std::shared_ptr<world::GeneratorBuild> generatorBuild;
			std::vector<std::unique_ptr<ModuleGenerator>> generators;

			// Set when the running build traps, and cleared by the next build that starts
			bool isStopped = false;

			TickTimer timer;

			// Counts the builds that started, so the engine can tell when this one has been replaced
			uint64_t buildCount = 0;

			// What it was loaded as, such as "base/sponge"
			std::string name;

			// Where the module is read from, and just its file name for messages, since the path can be long
			std::string path;
			std::string fileName;
			int64_t loadedTime = 0;
			int64_t lastSeenTime = 0;
		};

		world::CallContext ContextFor(Module& inout_module, world::OwnerId in_owner) const
		{
			return {
				.world = world,
				.player = player,
				.owner = in_owner,
				.commands = commands,
				.package = std::string_view(inout_module.name).substr(0, inout_module.name.find('/')),
				.functions = &inout_module,
			};
		}

		~State()
		{
			for (const std::unique_ptr<Module>& module : modules)
			{
				commands->RemoveAllOf(module->owner);
			}
		}

		// Behind pointers so a module stays where it is as more are loaded
		std::vector<std::unique_ptr<Module>> modules;

		int ticksSincePoll = 0;

		// Every module together, and whether it has been said that they take too long
		TickTimer timer;
		bool hasSaidSlow = false;

		// Moves Wasmtime's clock on, which is what a call's time limit is counted in. Declared after the
		// engine, so it has stopped before the engine goes
		std::jthread epochClock;

		// Looks up a function the module may or may not define. Leaving one out is fine, but one
		// defined with the wrong signature is an error, since calling it would be meaningless
		template <typename Params, typename Result>
		static Error FindExport(const Module& in_module, wasmtime::Instance& in_instance, wasmtime::Store::Context in_context, std::string_view in_name, std::optional<wasmtime::TypedFunc<Params, Result>>& out_func)
		{
			out_func.reset();

			const std::optional<wasmtime::Extern> exported = in_instance.get(in_context, in_name);

			if (exported.has_value() == false)
			{
				return Error::NONE;
			}

			const wasmtime::Func* func = std::get_if<wasmtime::Func>(&*exported);

			if (func == nullptr)
			{
				SOLAR_LOG_ERR(MODULES, "{} exports {} as something other than a function", in_module.fileName, in_name);
				return Error::INVALID_DATA;
			}

			auto typed = func->typed<Params, Result>(in_context);

			if (!typed)
			{
				SOLAR_LOG_ERR(MODULES, "{} defines {}, but not with the parameters solar/Module.hpp declares", in_module.fileName, in_name);
				return Error::INVALID_DATA;
			}

			out_func = typed.ok();

			return Error::NONE;
		}

		// Compiles and starts a module from its file. Whatever was running is only replaced once the new
		// build has started cleanly, so a broken build leaves the old one running
		Error Start(Module& inout_module)
		{
			const std::string& fileName = inout_module.fileName;

			filesystem::Buffer file;

			if (filesystem::ReadFile(inout_module.path.c_str(), file) != Error::NONE)
			{
				return Error::FILESYSTEM_FAILURE;
			}

			// Validated before anything is compiled, so a malformed file is refused here and never runs
			auto compiled = wasmtime::Module::compile(engine, wasmtime::Span<uint8_t>(file.data, file.bytes));

			if (!compiled)
			{
				SOLAR_LOG_ERR(MODULES, "{} failed to compile: {}", fileName, compiled.err().message());
				return Error::INVALID_DATA;
			}

			// Known before any of it runs, as it decides what the module may do
			bool isGenerator = false;

			for (const wasmtime::ExportType::Ref& exported : compiled.ok().exports())
			{
				isGenerator = isGenerator || exported.name() == "OnGenerateChunk";
			}

			// Engine functions are defined in the linker as modules import them, so a function nothing
			// calls is never set up
			if (modules::DefineImports(linker, compiled.ok(), fileName, isGenerator) != Error::NONE)
			{
				return Error::INVALID_DATA;
			}

			if (const Error error = isGenerator ? StartGenerators(inout_module, compiled.ok()) : StartRunning(inout_module, compiled.ok()); error != Error::NONE)
			{
				return error;
			}

			inout_module.isStopped = false;
			inout_module.timer = {};
			++inout_module.buildCount;

			if (inout_module.buildCount == 1)
			{
				SOLAR_LOG_TRACE(MODULES, "Started {}", fileName);
			}
			else
			{
				SOLAR_LOG_INFO(MODULES, "Restarted {}", fileName);
			}

			return Error::NONE;
		}

		// The usual kind, which is one copy that ticks along with the game
		Error StartRunning(Module& inout_module, const wasmtime::Module& in_compiled)
		{
			const world::OwnerId owner = world->entities.AddOwner(inout_module.fileName);
			std::optional<Running> running;

			if (const Error error = StartCopy(inout_module, in_compiled, ContextFor(inout_module, owner), modules::mostMemory, running); error != Error::NONE)
			{
				// Whatever it made before stopping goes, and the build still running keeps its own
				world->entities.DestroyOwnedBy(owner);
				commands->RemoveAllOf(owner);
				return error;
			}

			// The new build has made its own, so the old build's go. Both changes land at the end of this
			// tick, so nothing is ever drawn with neither or both
			Retire(inout_module);

			inout_module.running = std::move(running);
			inout_module.owner = owner;
			commands->ReportShared(owner);

			return Error::NONE;
		}

		Error StartGenerators(Module& inout_module, const wasmtime::Module& in_compiled)
		{
			const auto build = std::make_shared<world::GeneratorBuild>();
			build->name = inout_module.fileName;

			world::GeneratorCall call{ .build = *build };
			std::vector<std::unique_ptr<ModuleGenerator>> generators;

			for (int index = 0; index < GetGeneratorCount(); ++index)
			{
				std::optional<Running> running;

				// They all say the same as they start, so only the first is heard
				std::optional<log::MuteScope> mute;

				if (index > 0)
				{
					mute.emplace();
				}

				if (const Error error = StartCopy(inout_module, in_compiled, { .world = world, .generator = &call }, modules::mostGeneratorMemory, running); error != Error::NONE)
				{
					// Whatever the first one did wrong has been said already
					if (mute.has_value())
					{
						mute.reset();
						SOLAR_LOG_ERR(MODULES, "{} started once, but not a second time for another thread", inout_module.fileName);
					}

					return error;
				}

				if (running->onTick.has_value())
				{
					SOLAR_LOG_ERR(MODULES, "{} has both OnGenerateChunk and OnTick. A module that makes terrain runs beside the game rather than in it, so move OnTick to another module", inout_module.fileName);
					return Error::INVALID_DATA;
				}

				generators.push_back(std::make_unique<WasmGenerator>(std::move(*running), *world, build));
			}

			Retire(inout_module);

			inout_module.generatorBuild = build;
			inout_module.generators = std::move(generators);

			return Error::NONE;
		}

		// Clears away the build before
		void Retire(Module& inout_module)
		{
			if (inout_module.running.has_value())
			{
				world->entities.DestroyOwnedBy(inout_module.owner);
				commands->RemoveAllOf(inout_module.owner);
			}

			inout_module.running.reset();
			inout_module.generatorBuild.reset();
			inout_module.generators.clear();
		}

		// Starts one copy of a module, acting on in_context and with no more than in_mostMemory bytes
		Error StartCopy(const Module& in_module, const wasmtime::Module& in_compiled, const world::CallContext& in_context, uint64_t in_mostMemory, std::optional<Running>& out_running)
		{
			const std::string& fileName = in_module.fileName;

			wasmtime::Store store(engine);

			// The size is for each memory, so there can only be one. Asking for more than it may have fails as it does on a
			// machine that has run out
			store.limiter(static_cast<int64_t>(in_mostMemory), mostTableEntries, 1, mostTables, 1);

			// WASI is what the C and C++ standard libraries are built on, so even a module using only
			// std::vector imports some of it. Nothing is granted, so there are no files, no environment
			// and no network. The console is shared so that a module which aborts can still say why
			wasmtime::WasiConfig wasi;
			wasi.inherit_stdout();
			wasi.inherit_stderr();

			auto configured = store.context().set_wasi(std::move(wasi));

			if (!configured)
			{
				SOLAR_LOG_ERR(MODULES, "Could not set up WASI for {}: {}", fileName, configured.err().message());
				return Error::MODULE_FAILURE;
			}

			// Everything from here on can run module code, instantiating included
			world::CallScope scope(in_context);

			// A new store's limit starts already used up
			StartCallTimer(store.context());
			auto instantiated = linker.instantiate(store.context(), in_compiled);

			if (!instantiated)
			{
				SOLAR_LOG_ERR(MODULES, "{} failed to start: {}", fileName, DescribeFailure(instantiated.err()));
				return Error::INVALID_DATA;
			}

			wasmtime::Instance instance = instantiated.ok();

			// A module built as a library rather than a program runs its static constructors in
			// _initialize, so that has to be called before anything else in it
			std::optional<LifecycleFunc> initialize;
			std::optional<LifecycleFunc> onInit;
			std::optional<LifecycleFunc> onTick;
			std::optional<GenerateChunkFunc> onGenerateChunk;
			std::optional<MakeRoomFunc> makeRoom;
			std::optional<CallFunctionFunc> callFunction;

			if (FindExport(in_module, instance, store.context(), "_initialize", initialize) != Error::NONE ||
				FindExport(in_module, instance, store.context(), "OnInit", onInit) != Error::NONE ||
				FindExport(in_module, instance, store.context(), "OnTick", onTick) != Error::NONE ||
				FindExport(in_module, instance, store.context(), "OnGenerateChunk", onGenerateChunk) != Error::NONE ||
				FindExport(in_module, instance, store.context(), "SolarMakeRoom", makeRoom) != Error::NONE ||
				FindExport(in_module, instance, store.context(), "SolarCallFunction", callFunction) != Error::NONE)
			{
				return Error::INVALID_DATA;
			}

			for (const std::optional<LifecycleFunc>& func : { initialize, onInit })
			{
				if (func.has_value() == false)
				{
					continue;
				}

				StartCallTimer(store.context());
				auto called = func->call(store.context(), {});

				if (!called)
				{
					SOLAR_LOG_ERR(MODULES, "{} stopped while starting: {}", fileName, DescribeFailure(called.err()));
					return Error::INVALID_DATA;
				}
			}

			std::optional<wasmtime::Memory> memory;

			if (const std::optional<wasmtime::Extern> exported = instance.get(store.context(), "memory"); exported.has_value())
			{
				if (const wasmtime::Memory* const found = std::get_if<wasmtime::Memory>(&*exported))
				{
					memory = *found;
				}
			}

			out_running.emplace(std::move(store), onTick, onGenerateChunk, makeRoom, callFunction, memory);

			return Error::NONE;
		}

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

		// Goes by how long a module really took, engine functions it called included, as that is what holds up the game
		void AddTime(Module& inout_module, double in_milliseconds)
		{
			if (inout_module.isStopped)
			{
				inout_module.timer = {};
				return;
			}

			inout_module.timer.Add(in_milliseconds);

			if (inout_module.timer.IsTooFarBehind() == false)
			{
				return;
			}

			SOLAR_LOG_ERR(
				MODULES,
				"{} stopped: its OnTick takes {:.1f} ms and a tick is only {:.1f}, so the game could not keep up",
				inout_module.fileName,
				inout_module.timer.GetAverage(),
				TickTimer::tickMilliseconds
			);

			inout_module.isStopped = true;
			inout_module.timer = {};

			// Whether the others can keep up without it remains to be seen
			timer = {};
		}

		// Modules that are fine alone can still be too much together. None of them is at fault, so it is only said
		void AddTotalTime(double in_milliseconds)
		{
			timer.Add(in_milliseconds);

			if (timer.IsKeepingUp())
			{
				hasSaidSlow = false;
			}

			if (hasSaidSlow || timer.IsTooFarBehind() == false)
			{
				return;
			}

			const auto slowest = std::max_element(modules.begin(), modules.end(), [](const auto& in_left, const auto& in_right)
			{
				return in_left->timer.GetAverage() < in_right->timer.GetAverage();
			});

			// It will be stopped, which says enough
			if ((*slowest)->timer.GetAverage() > TickTimer::tickMilliseconds)
			{
				return;
			}

			SOLAR_LOG_WARN(
				MODULES,
				"The modules take {:.1f} ms a tick together and a tick is only {:.1f}, so the game runs slowly. {} takes the most, {:.1f} ms",
				timer.GetAverage(),
				TickTimer::tickMilliseconds,
				(*slowest)->fileName,
				(*slowest)->timer.GetAverage()
			);

			hasSaidSlow = true;
		}

		void Poll(Module& inout_module)
		{
			int64_t time = 0;

			if (filesystem::GetModifiedTime(inout_module.path.c_str(), time) != Error::NONE)
			{
				return;
			}

			// Restarted only once a changed file has stopped changing. A build writes the file in
			// pieces, so acting on the first poll that notices risks reading half of one
			const bool settled = time != inout_module.loadedTime && time == inout_module.lastSeenTime;

			inout_module.lastSeenTime = time;

			if (settled == false)
			{
				return;
			}

			inout_module.loadedTime = time;

			SOLAR_LOG_TRACE(MODULES, "{} changed on disk, restarting it", inout_module.fileName);

			// A build that fails to start has already said why, and whatever was running carries on
			(void)Start(inout_module);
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

		state->epochClock = std::jthread([&engine = state->engine](std::stop_token in_stop)
		{
			while (!in_stop.stop_requested())
			{
				std::this_thread::sleep_for(epochInterval);
				engine.increment_epoch();
			}
		});

		auto defined = state->linker.define_wasi();

		if (!defined)
		{
			SOLAR_LOG_ERR(MODULES, "Could not give modules WASI: {}", defined.err().message());
			return Error::MODULE_FAILURE;
		}

		// Each load defines the engine functions its module imports, and a reload defines them again
		state->linker.allow_shadowing(true);

#if SOLAR_MODULE_REBUILD_ENABLED
		builder.Start();
#endif

		return Error::NONE;
	}

	Error ModuleRuntime::Load(const char* in_name)
	{
		SOLAR_ASSERT(state != nullptr, "Load called before Initialize");

		State::Module& module = *state->modules.emplace_back(std::make_unique<State::Module>());

		module.name = in_name;
		module.fileName = module.name + ".wasm";

		// Dev builds read straight from where the module build writes, so a module rebuilt while the
		// game runs is seen without being copied anywhere. A shipped game finds them beside itself
#if SOLAR_MODULE_REBUILD_ENABLED
		module.path = std::string(SOLAR_MODULE_OUTPUT_DIR) + "/" + module.fileName;
#else
		module.path = "game/" + module.fileName;
#endif

		// Recorded before the file is read, so a module that fails to start is reported once and then
		// left alone until it changes
		module.loadedTime = 0;
		(void)filesystem::GetModifiedTime(module.path.c_str(), module.loadedTime);
		module.lastSeenTime = module.loadedTime;

		return state->Start(module);
	}

	void ModuleRuntime::Tick()
	{
		SOLAR_ASSERT(state != nullptr, "Tick called before Initialize");

		double total = 0.0;

		// In the order they were loaded, so one module always sees what an earlier one did this tick
		for (const std::unique_ptr<State::Module>& module : state->modules)
		{
			if (module->running.has_value() == false || module->running->onTick.has_value() == false || module->isStopped)
			{
				continue;
			}

			Running& running = *module->running;
			world::CallScope scope(state->ContextFor(*module, module->owner));

			StartCallTimer(running.store.context());
			const auto started = std::chrono::steady_clock::now();
			auto called = running.onTick->call(running.store.context(), {});
			const double milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();

			// A trap is a bug in the module, such as reading outside its memory. It is stopped rather
			// than called again every tick, and the next build that starts replaces it
			if (!called)
			{
				SOLAR_LOG_ERR(MODULES, "{} stopped: {}", module->fileName, DescribeFailure(called.err()));
				module->isStopped = true;
			}

			total += milliseconds;
			state->AddTime(*module, milliseconds);
		}

		state->AddTotalTime(total);

		if (++state->ticksSincePoll >= ticksBetweenPolls)
		{
			state->ticksSincePoll = 0;

			for (const std::unique_ptr<State::Module>& module : state->modules)
			{
				state->Poll(*module);
			}
		}
	}

	std::vector<std::unique_ptr<ModuleGenerator>> ModuleRuntime::TakeGenerators(std::string_view in_module)
	{
		SOLAR_ASSERT(state != nullptr, "TakeGenerators called before Initialize");

		State::Module* const module = state->Find(in_module);

		return module != nullptr ? std::exchange(module->generators, {}) : std::vector<std::unique_ptr<ModuleGenerator>>();
	}

	uint64_t ModuleRuntime::GetBuildCount(std::string_view in_module) const
	{
		SOLAR_ASSERT(state != nullptr, "GetBuildCount called before Initialize");

		const State::Module* module = state->Find(in_module);

		return module != nullptr ? module->buildCount : 0;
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

		State::Module& module = *state->modules[static_cast<size_t>(in_index)];

		return {
			.name = module.name,
			.isRunning = module.generatorBuild != nullptr ? module.generatorBuild->hasStopped == false : module.running.has_value() && module.isStopped == false,
			.buildCount = module.buildCount,
			.tickMilliseconds = module.timer.GetAverage(),
			.memory = module.generatorBuild != nullptr ? module.generatorBuild->memory.load() : module.running.has_value() ? module.running->GetMemory() : 0,
		};
	}
}
