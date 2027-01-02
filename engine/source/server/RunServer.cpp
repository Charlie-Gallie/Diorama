#include "solar/server/RunServer.hpp"

#include "core/Arguments.hpp"
#include "core/LogScope.hpp"
#include "server/Server.hpp"
#include "server/Terminal.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace solar
{
namespace
{
constexpr std::string_view seedArgument = "--seed=";
constexpr std::string_view WORLD_ARGUMENT = "--world=";
constexpr std::string_view ticksArgument = "--ticks=";

// This far behind it gives up on catching up, as a long stall would otherwise be followed by a burst
// of ticks that takes even longer
constexpr std::chrono::milliseconds furthestBehind{ 250 };

// Windows runs the handler on a thread of its own
std::atomic<bool> wantsToStop = false;
static_assert(std::atomic<bool>::is_always_lock_free, "A signal handler can only touch an atomic that takes no lock");
}

int RunServer(const ServerConfig& in_config)
{
	LogScope logScope("server");
	assertion::DisableMessageBox();

	uint64_t seed = world::defaultSeed;

	// Nothing is kept if it is empty, as with --world= by itself.
	std::string_view worldName = DEFAULT_WORLD;

	// Runs until stopped if it is 0
	uint64_t ticks = 0;

	for (int index = 1; index < in_config.argumentCount; ++index)
	{
		const std::string_view argument = in_config.arguments[index];

		if (argument.starts_with(WORLD_ARGUMENT))
		{
			worldName = argument.substr(WORLD_ARGUMENT.size());
		}
		else if (ReadArgument(argument, seedArgument, seed) == false &&
				 ReadArgument(argument, ticksArgument, ticks) == false)
		{
			SOLAR_LOG_WARN(CORE, "Ignoring unknown argument {}", argument);
		}
	}

	Server server;

	const std::string worldFolder = worldName.empty() ? std::string() : FindWorldFolder(in_config.gameName, worldName);

	if (server.Initialize(in_config.packages, seed, worldFolder) != Error::NONE)
	{
		SOLAR_LOG_FATAL(CORE, "Failed to start the server");
		return 1;
	}

	// Nobody may be watching, and everybody who joined would lose what they did.
	if (worldName.empty() == false && server.IsSaving() == false)
	{
		SOLAR_LOG_FATAL(CORE, "The world cannot be saved. Start with --world= to run without saving");
		return 1;
	}

	std::signal(SIGINT, [](int)
	{
		wantsToStop = true;
	});
	std::signal(SIGTERM, [](int)
	{
		wantsToStop = true;
	});

	SOLAR_LOG_INFO(CORE, "The server is running. Type help for what it can do, or stop to close it");

	Terminal terminal;

	const auto tickLength = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(world::tickSeconds));
	auto nextTick = std::chrono::steady_clock::now();

	while (wantsToStop == false && server.WantsToStop() == false && (ticks == 0 || server.GetWorld().tick < ticks))
	{
		for (std::string& line : terminal.TakeLines())
		{
			server.RunFromTerminal(std::move(line));
		}

		server.Tick();
		server.LoadChunks();

		nextTick += tickLength;

		if (const auto now = std::chrono::steady_clock::now(); now - nextTick > furthestBehind)
		{
			SOLAR_LOG_WARN(CORE, "The server is running {} ms behind, so it skips ahead", std::chrono::duration_cast<std::chrono::milliseconds>(now - nextTick).count());
			nextTick = now;
		}

		std::this_thread::sleep_until(nextTick);
	}

	int chunkCount = 0;
	server.GetWorld().terrain.ForEachChunk([&chunkCount](const world::ChunkCoord&, const world::Chunk&)
	{
		++chunkCount;
	});

	SOLAR_LOG_INFO(CORE, "Stopped after {} ticks, with {} entities and {} chunks with blocks in them", server.GetWorld().tick, server.GetWorld().entities.GetAliveCount(), chunkCount);

	return 0;
}
}
