#include "modules/ModuleRuntime.hpp"

#include "solar/core/Assert.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"

#include <wasmtime.hh>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>

namespace solar
{
	namespace
	{
		// About four times a second at 60 ticks a second. Often enough that a rebuild feels immediate,
		// rarely enough that asking the OS never matters
		constexpr int ticksBetweenPolls = 15;

		// What the engine calls in a module, which takes nothing and returns nothing
		using LifecycleFunc = wasmtime::TypedFunc<std::tuple<>, std::monostate>;

		// solar.log, as a module imports it. Anything wrong with what the module passed traps the module
		// rather than being trusted, which stops it the same way as any other bug inside it would
		wasmtime::Result<std::monostate, wasmtime::Trap> Log(wasmtime::Caller in_caller, uint32_t in_text, uint32_t in_length)
		{
			const std::optional<wasmtime::Extern> exported = in_caller.get_export("memory");
			const wasmtime::Memory* memory = exported.has_value() ? std::get_if<wasmtime::Memory>(&*exported) : nullptr;

			if (memory == nullptr)
			{
				return wasmtime::Trap("solar.log needs the module to export its memory");
			}

			const wasmtime::Span<uint8_t> bytes = memory->data(in_caller.context());

			// Added in 64 bits, where a range ending near the top of a 32-bit memory cannot wrap round
			if (uint64_t{ in_text } + in_length > bytes.size())
			{
				return wasmtime::Trap("solar.log was given text outside the module's memory");
			}

			const std::string_view text(reinterpret_cast<const char*>(bytes.data() + in_text), in_length);

			SOLAR_LOG_INFO(MODULES, "{}", text);

			return std::monostate();
		}
	}

	struct ModuleRuntime::WasmtimeState
	{
		// Compiles modules to native code. Declared first so it is destroyed last
		wasmtime::Engine engine;

		// The engine functions a module may import, shared by every module and every reload
		wasmtime::Linker linker{ engine };

		// A store owns a module's memory and everything it made, so replacing it whole is what gives a
		// rebuilt module a clean start
		struct Running
		{
			wasmtime::Store store;
			std::optional<LifecycleFunc> onTick;
		};

		std::optional<Running> running;

		// Set when the running module traps, and cleared by the next build that starts
		bool isStopped = false;

		// Where the module is read from, and just its file name for messages, since the path can be long
		std::string path;
		std::string fileName;
		int64_t loadedTime = 0;
		int64_t lastSeenTime = 0;
		int ticksSincePoll = 0;

		// Looks up a function the module may or may not define. Leaving one out is fine, but one
		// defined with the wrong signature is an error, since calling it would be meaningless
		Error FindLifecycleFunc(wasmtime::Instance& in_instance, wasmtime::Store::Context in_context, std::string_view in_name, std::optional<LifecycleFunc>& out_func)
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
				SOLAR_LOG_ERR(MODULES, "{} exports {} as something other than a function", fileName, in_name);
				return Error::INVALID_DATA;
			}

			auto typed = func->typed<std::tuple<>, std::monostate>(in_context);

			if (!typed)
			{
				SOLAR_LOG_ERR(MODULES, "{} defines {}, but it has to take nothing and return nothing", fileName, in_name);
				return Error::INVALID_DATA;
			}

			out_func = typed.ok();

			return Error::NONE;
		}

		// Compiles and starts the module at path. Whatever was running is only replaced once the new
		// build has started cleanly, so a broken build leaves the old one running
		Error Start()
		{
			filesystem::Buffer file;

			if (filesystem::ReadFile(path.c_str(), file) != Error::NONE)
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

			wasmtime::Store store(engine);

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

			auto instantiated = linker.instantiate(store.context(), compiled.ok());

			if (!instantiated)
			{
				SOLAR_LOG_ERR(MODULES, "{} failed to start: {}", fileName, instantiated.err().message());
				return Error::INVALID_DATA;
			}

			wasmtime::Instance instance = instantiated.ok();

			// A module built as a library rather than a program runs its static constructors in
			// _initialize, so that has to be called before anything else in it
			std::optional<LifecycleFunc> initialize;
			std::optional<LifecycleFunc> onInit;
			std::optional<LifecycleFunc> onTick;

			if (FindLifecycleFunc(instance, store.context(), "_initialize", initialize) != Error::NONE ||
				FindLifecycleFunc(instance, store.context(), "OnInit", onInit) != Error::NONE ||
				FindLifecycleFunc(instance, store.context(), "OnTick", onTick) != Error::NONE)
			{
				return Error::INVALID_DATA;
			}

			for (const std::optional<LifecycleFunc>& func : { initialize, onInit })
			{
				if (func.has_value() == false)
				{
					continue;
				}

				auto called = func->call(store.context(), {});

				if (!called)
				{
					SOLAR_LOG_ERR(MODULES, "{} stopped while starting: {}", fileName, called.err().message());
					return Error::INVALID_DATA;
				}
			}

			running.emplace(std::move(store), onTick);
			isStopped = false;

			SOLAR_LOG_INFO(MODULES, "Started {}", fileName);

			return Error::NONE;
		}

		void Poll()
		{
			if (path.empty() || ++ticksSincePoll < ticksBetweenPolls)
			{
				return;
			}

			ticksSincePoll = 0;

			int64_t time = 0;

			if (filesystem::GetModifiedTime(path.c_str(), time) != Error::NONE)
			{
				return;
			}

			// Restarted only once a changed file has stopped changing. A build writes the file in
			// pieces, so acting on the first poll that notices risks reading half of one
			const bool settled = time != loadedTime && time == lastSeenTime;

			lastSeenTime = time;

			if (settled == false)
			{
				return;
			}

			loadedTime = time;

			SOLAR_LOG_INFO(MODULES, "{} changed on disk, restarting it", fileName);

			// A build that fails to start has already said why, and whatever was running carries on
			(void)Start();
		}
	};

	ModuleRuntime::ModuleRuntime() = default;
	ModuleRuntime::~ModuleRuntime() = default;

	Error ModuleRuntime::Initialize()
	{
		state = std::make_unique<WasmtimeState>();

		auto defined = state->linker.define_wasi();

		if (!defined)
		{
			SOLAR_LOG_ERR(MODULES, "Could not give modules WASI: {}", defined.err().message());
			return Error::MODULE_FAILURE;
		}

		defined = state->linker.func_wrap("solar", "log", &Log);

		if (!defined)
		{
			SOLAR_LOG_ERR(MODULES, "Could not give modules solar.log: {}", defined.err().message());
			return Error::MODULE_FAILURE;
		}

#if SOLAR_MODULE_REBUILD_ENABLED
		builder.Initialize();
#endif

		return Error::NONE;
	}

	Error ModuleRuntime::Load(const char* in_name)
	{
		SOLAR_ASSERT(state != nullptr, "Load called before Initialize");

		state->fileName = std::string(in_name) + ".wasm";

		// Dev builds read straight from where the module build writes, so a module rebuilt while the
		// game runs is seen without being copied anywhere. A shipped game finds them beside itself
#if SOLAR_MODULE_REBUILD_ENABLED
		state->path = std::string(SOLAR_MODULE_OUTPUT_DIR) + "/" + state->fileName;
#else
		state->path = "mods/" + state->fileName;
#endif

		// Recorded before the file is read, so a module that fails to start is reported once and then
		// left alone until it changes
		state->loadedTime = 0;
		(void)filesystem::GetModifiedTime(state->path.c_str(), state->loadedTime);
		state->lastSeenTime = state->loadedTime;

		return state->Start();
	}

	void ModuleRuntime::Tick()
	{
		SOLAR_ASSERT(state != nullptr, "Tick called before Initialize");

		if (state->running.has_value() && state->running->onTick.has_value() && state->isStopped == false)
		{
			auto called = state->running->onTick->call(state->running->store.context(), {});

			// A trap is a bug in the module, such as reading outside its memory. It is stopped rather
			// than called again every tick, and the next build that starts replaces it
			if (!called)
			{
				SOLAR_LOG_ERR(MODULES, "{} stopped: {}", state->fileName, called.err().message());
				state->isStopped = true;
			}
		}

#if SOLAR_MODULE_REBUILD_ENABLED
		builder.Update();
#endif

		state->Poll();
	}
}
