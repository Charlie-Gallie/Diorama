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

		// Fixed until worlds can be created and saved
		constexpr uint64_t worldSeed = 20261220;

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

		// Asks the generator for every chunk the client can see and hands them to the renderer. All at
		// once on the main thread for now, which is a visible pause. Streaming and worker threads replace it
		void GenerateTerrain(ModuleRuntime& inout_modules, world::Terrain& inout_terrain, DebugClient& inout_client, Renderer& inout_renderer)
		{
			const auto start = std::chrono::steady_clock::now();
			const DebugClient::TerrainRegion region = inout_client.GetTerrainRegion();

			for (int64_t z = 0; z < region.size.z; ++z)
			{
				for (int64_t y = 0; y < region.size.y; ++y)
				{
					for (int64_t x = 0; x < region.size.x; ++x)
					{
						const world::ChunkCoord coord = { region.min.x + x, region.min.y + y, region.min.z + z };

						// One that stops has said why, and the rest would only stop the same way
						if (inout_modules.GenerateChunk(worldGenerator, coord) != Error::NONE)
						{
							return;
						}
					}
				}
			}

			const auto generated = std::chrono::steady_clock::now();

			if (inout_client.UploadTerrain(inout_renderer, inout_terrain) != Error::NONE)
			{
				SOLAR_LOG_ERR(WORLD, "Failed to hand the terrain to the renderer");
			}

			const auto uploaded = std::chrono::steady_clock::now();

			SOLAR_LOG_INFO(
				WORLD,
				"Generated the terrain in {:.0f} ms and uploaded it in {:.0f} ms",
				std::chrono::duration<double, std::milli>(generated - start).count(),
				std::chrono::duration<double, std::milli>(uploaded - generated).count()
			);
		}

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

			accumulator += frameTime;

			isRunning = UpdateEvents();

			while (accumulator >= fixedDeltaTime)
			{
				entities.BeginTick();
				player::SetInput(debugClient.SamplePlayerInput());
				modules.Tick();
				entities.EndTick();
				accumulator -= fixedDeltaTime;
			}

			const uint64_t build = modules.GetBuildCount(worldGenerator);

			if (debugClient.ConsumeRegenerateRequest() || build != generatedBuild)
			{
				generatedBuild = build;
				GenerateTerrain(modules, terrain, debugClient, renderer);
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

		return 0;
	}
}
