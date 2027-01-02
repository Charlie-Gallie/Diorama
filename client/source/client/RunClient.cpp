#include "solar/client/RunClient.hpp"

#include "client/Client.hpp"
#include "client/FrameRate.hpp"
#include "core/Arguments.hpp"
#include "core/LogScope.hpp"
#include "net/LoopbackLink.hpp"
#include "platform/Platform.hpp"
#include "server/Server.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Events.hpp"
#include "solar/platform/Input.hpp"

#include <charconv>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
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

constexpr std::string_view windowedArgument = "--windowed";
constexpr std::string_view scriptArgument = "--script=";
constexpr std::string_view seedArgument = "--seed=";
constexpr std::string_view WORLD_ARGUMENT = "--world=";
constexpr std::string_view benchmarkArgument = "--benchmark";
constexpr std::string_view pingArgument = "--ping=";
constexpr std::string_view unevennessArgument = "--unevenness=";
constexpr std::string_view lossArgument = "--loss=";

// What the command line asks for, over what the executable did
struct Options
{
	WindowOptions window;
	uint64_t seed = world::defaultSeed;
	bool isBenchmarking = false;
	std::string_view script;

	// Nothing is kept if it is empty, as with --world= by itself.
	// Unless one is named, that goes for scripts and the benchmark, which should find the same world every time.
	std::optional<std::string_view> world;

	// As in net::FakeConditions
	uint64_t ping = 0;
	uint64_t unevenness = 0;
	uint64_t loss = 0;
};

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

Options ReadOptions(const ClientConfig& in_config)
{
	Options options;
	options.window = {
		.title = in_config.windowTitle,
		.width = in_config.windowWidth,
		.height = in_config.windowHeight,
		.isMaximised = in_config.startsMaximised,
	};

	for (int index = 1; index < in_config.argumentCount; ++index)
	{
		const std::string_view argument = in_config.arguments[index];

		if (argument.starts_with(windowedArgument))
		{
			options.window.isMaximised = false;
			options.window.canStartFullscreen = false;
			ReadWindowSize(argument.substr(windowedArgument.size()), options.window.width, options.window.height);
		}
		else if (argument.starts_with(WORLD_ARGUMENT))
		{
			options.world = argument.substr(WORLD_ARGUMENT.size());
		}
		else if (argument == benchmarkArgument)
		{
			options.isBenchmarking = true;
		}
#if SOLAR_DEV_SCRIPT_ENABLED
		else if (argument.starts_with(scriptArgument))
		{
			options.script = argument.substr(scriptArgument.size());
		}
#endif
		else if (ReadArgument(argument, seedArgument, options.seed) == false &&
				 ReadArgument(argument, pingArgument, options.ping) == false &&
				 ReadArgument(argument, unevennessArgument, options.unevenness) == false &&
				 ReadArgument(argument, lossArgument, options.loss) == false)
		{
			SOLAR_LOG_WARN(CORE, "Ignoring unknown argument {}", argument);
		}
	}

	return options;
}

struct InputScope
{
	InputScope()
	{
		input::Initialize();
	}
	~InputScope()
	{
		input::Shutdown();
	}

	InputScope(const InputScope&) = delete;
	InputScope& operator=(const InputScope&) = delete;
};
}

int RunClient(const ClientConfig& in_config)
{
	LogScope logScope("client");

	const Options options = ReadOptions(in_config);

	Platform platform;
	if (platform.Initialize(Platform::Subsystem::VIDEO) != Error::NONE)
	{
		SOLAR_LOG_FATAL(PLATFORM, "Failed to initialize platform");
		return 1;
	}

	InputScope inputScope;

	net::LoopbackLink link;
	link.GetConditions() = {
		.ping = static_cast<float>(options.ping),
		.unevenness = static_cast<float>(options.unevenness),
		.loss = static_cast<float>(options.loss),
	};

	// The client shows what the server knows in the debug panel, so it is declared after and goes first
	Server server;
	Client client;

	const DebugUiCallback debugUi = in_config.debugUi != nullptr ? in_config.debugUi : DrawFrameRate;

	// The window comes up before anything slow happens
	if (client.Initialize(options.window, debugUi) != Error::NONE)
	{
		SOLAR_LOG_FATAL(CORE, "Failed to start the client");
		return 1;
	}

	if (client.WantsToQuit())
	{
		return 0;
	}

	const bool isPlaying = options.isBenchmarking == false && options.script.empty();
	const std::string_view worldName = options.world.value_or(isPlaying ? DEFAULT_WORLD : std::string_view());
	const std::string worldFolder = worldName.empty() ? std::string() : FindWorldFolder(in_config.gameName, worldName);

	if (server.Initialize(in_config.packages, options.seed, worldFolder) != Error::NONE)
	{
		SOLAR_LOG_FATAL(CORE, "Failed to start the server");
		return 1;
	}

	if (worldName.empty() == false && server.IsSaving() == false)
	{
		client.SetTitle((std::string(in_config.windowTitle) + " (Not Saved)").c_str());
	}

	// It is their own game
	server.Connect(link.GetServerEnd(), commands::Access::OWNER);

	if (client.Join(server, link.GetClientEnd(), link.GetConditions()) != Error::NONE)
	{
		SOLAR_LOG_FATAL(CORE, "Failed to join the game");
		return 1;
	}

	if (options.isBenchmarking)
	{
		client.StartBenchmark(true);
	}

	if (options.script.empty() == false && client.StartScript(options.script) != Error::NONE)
	{
		return 1;
	}

	// steady_clock, not system_clock: the latter can jump when the OS syncs time.
	auto previousTime = std::chrono::steady_clock::now();
	double accumulator = 0.0;

	bool isRunning = true;
	while (isRunning)
	{
		// Any waiting happens before the keyboard and mouse are read rather than after, so that what is drawn goes by where
		// they are now
		client.WaitUntilReady();

		const auto currentTime = std::chrono::steady_clock::now();
		double frameTime = std::chrono::duration<double>(currentTime - previousTime).count();
		previousTime = currentTime;

		if (frameTime > maxFrameTime)
		{
			frameTime = maxFrameTime;
		}

		// One tick to a frame however long each takes, so a script plays the same every time
		if (client.IsScripted())
		{
			frameTime = fixedDeltaTime;
			accumulator = 0.0;
		}

		accumulator += frameTime;

		isRunning = UpdateEvents();
		client.ReadActions();

		while (accumulator >= fixedDeltaTime)
		{
			client.Tick();
			server.Tick();
			link.Advance(fixedDeltaTime);

			// Straight after, so that whatever the server says is read in the tick it was said
			client.ReadMessages();
			client.MoveEntities();

			accumulator -= fixedDeltaTime;
		}

		server.LoadChunks();

		client.ReadMessages();
		client.UpdateTerrain();

		// Nothing can be drawn, so rather than spin, sleep until the next tick is due. The server still
		// has to keep ticking, as others may be playing on it
		if (client.IsMinimised())
		{
			std::this_thread::sleep_for(std::chrono::duration<double>(fixedDeltaTime - accumulator));
			continue;
		}

		// How far the next tick has got, from 0 just after one ran to almost 1 just before the
		// next. A frame lands between ticks, so anything that moves in ticks is drawn this far
		// from its previous state towards its current one, which is what keeps motion smooth
		// at any frame rate. The cost is that what is drawn is always up to one tick behind
		const float alpha = static_cast<float>(accumulator / fixedDeltaTime);

		client.Draw(static_cast<float>(frameTime), alpha);

		if (client.WantsToQuit())
		{
			isRunning = false;
		}
	}

	client.SaveSettings();

	return 0;
}
}
