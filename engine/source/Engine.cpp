#include "solar/Engine.hpp"

#include "DebugClient.hpp"
#include "modules/ModuleRuntime.hpp"
#include "platform/Platform.hpp"
#include "solar/core/DebugUiHook.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Events.hpp"
#include "solar/platform/Window.hpp"
#include "solar/render/Renderer.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

#include <chrono>
#include <string_view>
#include <thread>

namespace solar
{
	namespace
	{
		// The simulation always advances in whole steps of this size, so physics and
		// (later) network prediction stay deterministic regardless of frame rate.
		constexpr double fixedDeltaTime = 1.0 / 60.0;

		// One long stall must not queue up hundreds of catch-up steps, which would
		// take even longer to run - the "spiral of death". Dropping simulation time
		// makes the game briefly run slow instead of freezing permanently.
		constexpr double maxFrameTime = 0.25;

		// The game's own modules, started and ticked in this order. Stands in for a list of installed
		// packages until packages have manifests
		constexpr const char* gameModules[] = {
			"base/sponge",
		};

		// RAII so the early failure returns below cannot skip Shutdown.
		struct LogScope
		{
			LogScope() { log::Initialize(); }
			~LogScope() { log::Shutdown(); }

			LogScope(const LogScope&) = delete;
			LogScope& operator=(const LogScope&) = delete;
		};

		// Makes the store the one entity functions act on for as long as it exists
		struct CurrentStoreScope
		{
			explicit CurrentStoreScope(world::EntityStore& in_store) { world::SetCurrentStore(&in_store); }
			~CurrentStoreScope() { world::SetCurrentStore(nullptr); }

			CurrentStoreScope(const CurrentStoreScope&) = delete;
			CurrentStoreScope& operator=(const CurrentStoreScope&) = delete;
		};
	}

	int Run(const EngineConfig& in_config)
	{
		LogScope logScope;

		Platform platform;
		if (platform.Initialize(Platform::Subsystem::VIDEO) != Error::NONE)
		{
			SOLAR_LOG_FATAL(PLATFORM, "Failed to initialize platform");
			return 1;
		}

		Window window;
		if (window.Construct(
				in_config.windowTitle,
				in_config.windowWidth,
				in_config.windowHeight
			) != Error::NONE)
		{
			SOLAR_LOG_FATAL(PLATFORM, "Failed to initialize window");
			return 1;
		}

		// A minimised window has no surface to build a swapchain from, and claiming it for the GPU
		// then reports success without the claim sticking
		if (window.WaitUntilRestored() == false)
		{
			return 0;
		}

		Renderer renderer;
		if (renderer.Initialize(window, in_config.debugUi) != Error::NONE)
		{
			SOLAR_LOG_FATAL(RENDER, "Failed to initialize renderer");
			return 1;
		}

		// TODO: becomes a module the client registers once modules exist
		// The world's blocks. Filled with test ground by the debug client until a generator module does it
		world::Terrain terrain;

		DebugClient debugClient;
		if (debugClient.Initialize(renderer, terrain) != Error::NONE)
		{
			SOLAR_LOG_FATAL(CORE, "Failed to initialize debug client");
			return 1;
		}

		for (int index = 1; index < in_config.argumentCount; ++index)
		{
			const std::string_view argument = in_config.arguments[index];

			if (argument == "--benchmark")
			{
				debugClient.StartBenchmark();
			}
			else
			{
				SOLAR_LOG_WARN(CORE, "Ignoring unknown argument {}", argument);
			}
		}

		// Declared before the module runtime, which spawns into it, so it is destroyed after
		world::EntityStore entities;
		CurrentStoreScope currentStoreScope(entities);

		ModuleRuntime modules;
		if (modules.Initialize(entities) != Error::NONE)
		{
			SOLAR_LOG_FATAL(MODULES, "Failed to initialize the module runtime");
			return 1;
		}

		// A module that fails to load has already said why. It is watched rather than fatal, so the
		// next good build starts without a restart
		for (const char* module : gameModules)
		{
			(void)modules.Load(module);
		}

		// steady_clock, not system_clock: the latter can jump when the OS syncs time.
		auto previousTime = std::chrono::steady_clock::now();
		double accumulator = 0.0;

		bool isRunning = true;
		while (isRunning)
		{
			const auto currentTime = std::chrono::steady_clock::now();
			double frameTime = std::chrono::duration<double>(currentTime - previousTime).count();
			previousTime = currentTime;

			if (frameTime > maxFrameTime)
			{
				frameTime = maxFrameTime;
			}

			accumulator += frameTime;

			isRunning = UpdateEvents();

			while (accumulator >= fixedDeltaTime)
			{
				entities.BeginTick();
				modules.Tick();
				entities.EndTick();
				accumulator -= fixedDeltaTime;
			}

			// Nothing can be drawn, so rather than spin, sleep until the next tick is due. The
			// simulation still has to keep ticking here once a server runs in this process
			if (window.IsMinimised())
			{
				std::this_thread::sleep_for(std::chrono::duration<double>(fixedDeltaTime - accumulator));
				continue;
			}

			// How far the next tick has got, from 0 just after one ran to almost 1 just before the
			// next. A frame lands between ticks, so anything that moves in ticks is drawn this far
			// from its previous state towards its current one, which is what keeps motion smooth
			// at any frame rate. The cost is that what is drawn is always up to one tick behind
			const float alpha = static_cast<float>(accumulator / fixedDeltaTime);

			debugClient.Update(window, renderer, entities, static_cast<float>(frameTime), alpha);

			renderer.Render(
				debugClient.GetCamera(),
				debugClient.GetInstances(),
				debugClient.GetInstanceCount(),
				debugClient.GetDebugUi()
			);

			if (debugClient.WantsToQuit())
			{
				isRunning = false;
			}
		}

		return 0;
	}
}
