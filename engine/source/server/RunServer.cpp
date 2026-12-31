#include "solar/server/RunServer.hpp"

#include "core/Arguments.hpp"
#include "core/LogScope.hpp"
#include "server/Server.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <string_view>
#include <thread>

namespace solar
{
	namespace
	{
		constexpr std::string_view seedArgument = "--seed=";
		constexpr std::string_view ticksArgument = "--ticks=";

		// Kept loaded around the origin, where players start. Everything else is loaded around whoever is
		// there, and nobody can join yet
		constexpr world::ChunkBox spawnBox = { .min = { -4, -2, -4 }, .size = { 8, 4, 8 } };

		// This far behind it gives up on catching up, as a long stall would otherwise be followed by a burst
		// of ticks that takes even longer
		constexpr std::chrono::milliseconds furthestBehind{ 250 };

		// Windows runs the handler on a thread of its own
		std::atomic<bool> wantsToStop = false;
		static_assert(std::atomic<bool>::is_always_lock_free, "A signal handler can only touch an atomic that takes no lock");
	}

	int RunServer(const ServerConfig& in_config)
	{
		LogScope logScope;
		assertion::DisableMessageBox();

		uint64_t seed = world::defaultSeed;

		// Runs until stopped if it is 0
		uint64_t ticks = 0;

		for (int index = 1; index < in_config.argumentCount; ++index)
		{
			const std::string_view argument = in_config.arguments[index];

			if (ReadArgument(argument, seedArgument, seed) == false && ReadArgument(argument, ticksArgument, ticks) == false)
			{
				SOLAR_LOG_WARN(CORE, "Ignoring unknown argument {}", argument);
			}
		}

		Server server;

		if (server.Initialize(in_config.packages, seed) != Error::NONE)
		{
			SOLAR_LOG_FATAL(CORE, "Failed to start the server");
			return 1;
		}

		std::signal(SIGINT, [](int) { wantsToStop = true; });
		std::signal(SIGTERM, [](int) { wantsToStop = true; });

		server.SetWantedChunks(spawnBox, {});
		SOLAR_LOG_INFO(CORE, "The server is running. Ctrl+C stops it");

		const auto tickLength = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(world::tickSeconds));
		auto nextTick = std::chrono::steady_clock::now();

		while (wantsToStop == false && (ticks == 0 || server.GetWorld().tick < ticks))
		{
			server.Tick();
			server.LoadChunks();

			// Nobody is there to be sent them
			(void)server.TakeLoadedChunks();

			nextTick += tickLength;

			if (const auto now = std::chrono::steady_clock::now(); now - nextTick > furthestBehind)
			{
				SOLAR_LOG_WARN(CORE, "The server is running {} ms behind, so it skips ahead", std::chrono::duration_cast<std::chrono::milliseconds>(now - nextTick).count());
				nextTick = now;
			}

			std::this_thread::sleep_until(nextTick);
		}

		int chunkCount = 0;
		server.GetWorld().terrain.ForEachChunk([&chunkCount](const world::ChunkCoord&, const world::Chunk&) { ++chunkCount; });

		SOLAR_LOG_INFO(CORE, "Stopped after {} ticks, with {} entities and {} chunks with blocks in them", server.GetWorld().tick, server.GetWorld().entities.GetAliveCount(), chunkCount);

		return 0;
	}
}
