#include "solar/Engine.hpp"

#include "DebugClient.hpp"
#include "modules/ModuleRuntime.hpp"
#include "platform/Platform.hpp"
#include "player/LocalPlayer.hpp"
#include "solar/core/DebugUiHook.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Events.hpp"
#include "solar/platform/Input.hpp"
#include "solar/platform/Window.hpp"
#include "solar/render/Renderer.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"
#include "world/TerrainStreamer.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <string_view>
#include <thread>

namespace solar
{
	namespace
	{
		// The simulation always advances in whole steps of this size, so physics and
		// (later) network prediction stay deterministic regardless of frame rate.
		constexpr double fixedDeltaTime = world::tickSeconds;

		// One long stall must not queue up hundreds of catch-up steps, which would
		// take even longer to run - the "spiral of death". Dropping simulation time
		// makes the game briefly run slow instead of freezing permanently.
		constexpr double maxFrameTime = 0.25;

		// The game's own modules, started and ticked in this order. Stands in for a list of installed
		// packages until packages have manifests
		constexpr const char* gameModules[] = {
			"base/sponge",
			"base/worldgen",
			"base/player",
		};

		// The module that decides what the terrain is, by answering OnGenerateChunk
		constexpr const char* worldGenerator = "base/worldgen";

		constexpr std::string_view windowedArgument = "--windowed";
		constexpr std::string_view scriptArgument = "--script=";
		constexpr std::string_view seedArgument = "--seed=";

		// Until worlds can be created and saved, the one there is unless --seed says otherwise
		constexpr uint64_t worldSeed = 20261220;

		// Reads the =640x360 of --windowed=640x360. Leaves the size alone if there is none that makes sense
		void ReadWindowSize(std::string_view in_text, int32_t& inout_width, int32_t& inout_height)
		{
			const size_t middle = in_text.find('x');

			if (in_text.starts_with('=') == false || middle == std::string_view::npos)
			{
				return;
			}

			int32_t width = 0;
			int32_t height = 0;
			std::from_chars(in_text.data() + 1, in_text.data() + middle, width);
			std::from_chars(in_text.data() + middle + 1, in_text.data() + in_text.size(), height);

			if (width > 0 && height > 0)
			{
				inout_width = width;
				inout_height = height;
			}
		}

		// RAII so the early failure returns below cannot skip Shutdown.
		struct LogScope
		{
			LogScope() { log::Initialize(); }
			~LogScope() { log::Shutdown(); }

			LogScope(const LogScope&) = delete;
			LogScope& operator=(const LogScope&) = delete;
		};

		struct InputScope
		{
			InputScope() { input::Initialize(); }
			~InputScope() { input::Shutdown(); }

			InputScope(const InputScope&) = delete;
			InputScope& operator=(const InputScope&) = delete;
		};

		// Makes the terrain the one terrain functions act on for as long as it exists
		struct CurrentTerrainScope
		{
			explicit CurrentTerrainScope(world::Terrain& in_terrain) { world::SetCurrentTerrain(&in_terrain); }
			~CurrentTerrainScope() { world::SetCurrentTerrain(nullptr); }

			CurrentTerrainScope(const CurrentTerrainScope&) = delete;
			CurrentTerrainScope& operator=(const CurrentTerrainScope&) = delete;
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

		InputScope inputScope;

		// Looked for ahead of the rest, as the window comes first
		bool isMaximised = in_config.startsMaximised;
		int32_t windowWidth = in_config.windowWidth;
		int32_t windowHeight = in_config.windowHeight;

		for (int index = 1; index < in_config.argumentCount; ++index)
		{
			const std::string_view argument = in_config.arguments[index];

			if (argument.starts_with(windowedArgument))
			{
				isMaximised = false;
				ReadWindowSize(argument.substr(windowedArgument.size()), windowWidth, windowHeight);
			}
		}

		Window window;
		if (window.Construct(
				in_config.windowTitle,
				windowWidth,
				windowHeight,
				isMaximised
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

		// The world's blocks, filled by the generator module. The debug client registers the block types
		world::Terrain terrain;
		terrain.SetSeed(worldSeed);
		CurrentTerrainScope currentTerrainScope(terrain);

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
				debugClient.StartBenchmark(true);
			}
			else if (argument.starts_with(seedArgument))
			{
				uint64_t seed = worldSeed;
				std::from_chars(argument.data() + seedArgument.size(), argument.data() + argument.size(), seed);
				terrain.SetSeed(seed);
			}
#if SOLAR_DEV_SCRIPT_ENABLED
			else if (argument.starts_with(scriptArgument))
			{
				if (debugClient.StartScript(argument.substr(scriptArgument.size())) != Error::NONE)
				{
					return 1;
				}
			}
#endif
			else if (argument.starts_with(windowedArgument) == false)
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

		// Keeps the terrain around the player generated and on the GPU
		world::TerrainStreamer streamer;

		// The generator build the terrain was last made by. A new one regenerates it, so saving the
		// generator changes the world on screen
		uint64_t generatedBuild = 0;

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

			// One tick to a frame however long each takes, so a script plays the same every time
			if (debugClient.IsScripted())
			{
				frameTime = fixedDeltaTime;
				accumulator = 0.0;
			}

			accumulator += frameTime;

			isRunning = UpdateEvents();

			while (accumulator >= fixedDeltaTime)
			{
				entities.BeginTick();
				player::SetInput(debugClient.SamplePlayerInput(entities));
				modules.Tick();
				entities.EndTick();
				accumulator -= fixedDeltaTime;
			}

			const uint64_t build = modules.GetBuildCount(worldGenerator);

			if (debugClient.ConsumeRegenerateRequest() || build != generatedBuild)
			{
				generatedBuild = build;
				streamer.RegenerateAll();
			}

			streamer.Update(debugClient.GetStreamingFocus(entities, terrain), worldGenerator, modules, terrain, renderer);
			const world::TerrainStreamer::Status streaming = streamer.GetStatus();
			debugClient.SetStreamingStatus(streaming);

			// A little short of where the box is sure to reach, so the last of the fade is never cut off
			renderer.SetTerrainFade(
				Vec3(static_cast<float>(streaming.focus.x), static_cast<float>(streaming.focus.y), static_cast<float>(streaming.focus.z)),
				static_cast<float>(streaming.loadedRadius) - 2.0f
			);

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

			debugClient.Update(window, renderer, entities, terrain, modules, static_cast<float>(frameTime), alpha);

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

		debugClient.SaveSettings();

		return 0;
	}
}
