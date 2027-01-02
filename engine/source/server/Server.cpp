#include "server/Server.hpp"

#include "commands/Call.hpp"
#include "solar/core/Log.hpp"
#include "world/ChunkBox.hpp"
#include "world/ChunkPacking.hpp"
#include "world/WorldLimits.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace solar
{
namespace
{
// Kept loaded around the origin, where players start, while nobody is there
constexpr world::ChunkBox spawnBox = { .min = { -4, -2, -4 }, .size = { 8, 4, 8 } };

// The terrain a player can be given, in chunks along each side. Seeing further is an advantage, so the most is up to
// the server whatever a client has room for. Less than the least and it could not be kept around them
constexpr world::ChunkCoord mostView = { 16, 8, 16 };
constexpr int64_t leastView = 4;

// How many chunks are sent at a time, which is a little more than a client puts on the GPU in a frame. More while most of
// the terrain is missing and until all of it is there, as filling it matters more than a steady frame rate then
constexpr size_t mostChunksSent = 8;
constexpr size_t mostChunksSentFilling = 32;

// How many commands a player can send at once, and how many a second after that
constexpr double mostCommandsAtOnce = 20.0;
constexpr double commandsPerSecond = 10.0;

// The same for clicks, which is more than anybody can do by hand.
constexpr double MOST_ACTIONS_AT_ONCE = 20.0;
constexpr double ACTIONS_PER_SECOND = 30.0;

DVec3 ToMeters(const world::BlockPosition& in_block)
{
	constexpr double BLOCK_METERS = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;

	return {
		static_cast<double>(in_block.x) * BLOCK_METERS,
		static_cast<double>(in_block.y) * BLOCK_METERS,
		static_cast<double>(in_block.z) * BLOCK_METERS,
	};
}
}

Server::~Server()
{
	if (save.CanWrite() && save.Save(world) != Error::NONE)
	{
		SOLAR_LOG_ERR(CORE, "The last changes to the world could not be saved");
	}
}

Error Server::Initialize(
	std::span<const std::string_view> in_packages,
	uint64_t in_seed,
	const std::string& in_worldFolder
)
{
	world.seed = in_seed;
	AddCommands();

	for (const std::string_view name : in_packages)
	{
		Package package;

		if (const Error error = LoadPackage(name, blockTypes, package); error != Error::NONE)
		{
			SOLAR_LOG_ERR(CORE, "Could not load the package {}", name);
			return error;
		}

		packages.push_back(std::move(package));
	}

	// After the blocks, which it names, and before the modules, which may ask for the seed.
	if (in_worldFolder.empty() == false && save.Open(in_worldFolder, world) != Error::NONE)
	{
		SOLAR_LOG_ERR(CORE, "Could not open the world in {}, so this is a new one that is not saved", in_worldFolder);
	}

	if (const Error error = modules.Initialize(world, player, commands); error != Error::NONE)
	{
		return error;
	}

	for (const Package& package : packages)
	{
		for (const std::string& module : package.modules)
		{
			// One that fails to load has already said why. It is watched rather than fatal, so the next good
			// build starts without a restart
			(void)modules.Load(module.c_str());
		}

		// A later package replaces the terrain of the ones before it
		if (package.generator.empty() == false)
		{
			generator = package.generator;
		}
	}

	return Error::NONE;
}

void Server::Tick()
{
	ReadMessages();

	world.entities.BeginTick();
	RunCommands();
	modules.Tick();
	world.entities.EndTick();
	++world.tick;
	save.Update(world);

	SendEntities();
}

void Server::Connect(net::Connection& inout_connection, commands::Access in_access)
{
	client.Connect(inout_connection);
	access = in_access;

	if (access == commands::Access::OWNER && inout_connection.IsInProcess() == false)
	{
		SOLAR_LOG_ERR(NETWORK, "Somebody joining from elsewhere cannot own the server, so they have been let in as any other player");
		access = commands::Access::EVERYONE;
	}

	commandAllowance = mostCommandsAtOnce;
	actionAllowance = MOST_ACTIONS_AT_ONCE;
}

world::CallContext Server::MakeContext()
{
	return { .world = &world, .player = &player, .commands = &commands, .package = "server" };
}

void Server::AddCommands()
{
	const world::CallScope scope(MakeContext());

	commands::Add("help", [this](std::optional<std::string> in_command)
	{
		commands::ReplyWithHelp(commands.List({ .caller = { .access = commands::Access::OWNER }, .isTerminal = true }), in_command);
	}, { .help = "Shows every command, or one", .parameters = "command", .access = commands::Access::OWNER, .isTerminalOnly = true });

	commands::AddCall();

	commands::Add("save", [this]
	{
		if (save.CanWrite() == false)
		{
			commands::Refuse("This world is not being saved");
		}
		else if (save.Save(world) != Error::NONE)
		{
			commands::Refuse("Could not save the world, see the log");
		}
		else
		{
			commands::Reply("Saved the world");
		}
	}, { .help = "Saves the world now rather than in a few seconds", .access = commands::Access::OWNER });

	commands::Add("stop", [this]
	{
		wantsToStop = true;
		commands::Reply("Stopping");
	}, { .help = "Closes the server", .access = commands::Access::OWNER, .isTerminalOnly = true });
}

commands::Asker Server::GetPlayerAsker() const
{
	commands::Asker asker = { .caller = { .character = player.controlled, .access = access } };

	if (world.entities.IsAlive(player.controlled))
	{
		asker.position = world.entities.GetTransform(player.controlled).position;
	}

	return asker;
}

void Server::RunCommands()
{
	for (const std::string& line : std::exchange(terminalLines, {}))
	{
		commands.Run(line, { .caller = { .access = commands::Access::OWNER }, .isTerminal = true }, MakeContext(), [](commands::ReplyKind in_kind, std::string_view in_text)
		{
			if (in_kind == commands::ReplyKind::REFUSAL)
			{
				SOLAR_LOG_WARN(COMMANDS, "{}", in_text);
			}
			else
			{
				SOLAR_LOG_INFO(COMMANDS, "{}", in_text);
			}
		});
	}

	commandAllowance = std::min(commandAllowance + commandsPerSecond * world::tickSeconds, mostCommandsAtOnce);

	for (const std::string& line : std::exchange(playerLines, {}))
	{
		if (commands::IsPlainLine(line))
		{
			SOLAR_LOG_TRACE(COMMANDS, "The player ran: {}", line);
		}

		commands.Run(line, GetPlayerAsker(), MakeContext(), [this](commands::ReplyKind in_kind, std::string_view in_text)
		{
			client.Send(net::CommandReply{ .kind = in_kind, .text = std::string(in_text) });
		});
	}

	if (isReady && toldCommands != commands.GetRevision())
	{
		toldCommands = commands.GetRevision();
		client.Send(net::CommandList{ .commands = commands.List(GetPlayerAsker()) });
	}
}

void Server::LoadChunks()
{
	const uint64_t build = modules.GetBuildCount(generator);

	if (build != generatorBuild)
	{
		generatorBuild = build;
		chunks.SetGenerators(modules.TakeGenerators(generator));
	}

	if (hasJoined)
	{
		const DVec3 focus = GetTerrainFocus();
		chunks.SetWanted(world::FollowWithBox(chunks.GetBox(), viewSize, focus), world::ChunkOf(focus), world.terrain);
	}
	else
	{
		chunks.SetWanted(spawnBox, {}, world.terrain);
	}

	chunks.Load(world.terrain);

	for (const world::ChunkCoord& chunk : world.terrain.TakeChanged())
	{
		chunks.HandOnChanged(chunk, world.terrain);
	}

	SendChunks();
}

DVec3 Server::GetTerrainFocus() const
{
	// The origin if there is no player, as reads of an entity that does not exist give defaults
	return watched ? *watched : world.entities.GetTransform(player.controlled).position;
}

std::vector<net::BlockKind> Server::TakeUntoldBlocks()
{
	std::vector<net::BlockKind> blocks;

	for (const int count = blockTypes.GetCount(); toldBlocks < count; ++toldBlocks)
	{
		const world::BlockDefinition& block = blockTypes.Get({ static_cast<uint16_t>(toldBlocks) });
		blocks.push_back({ .name = block.name, .isSolid = block.isSolid, .isMissing = block.isMissing });
	}

	return blocks;
}

void Server::SendNewBlocks()
{
	if (isReady && toldBlocks < blockTypes.GetCount())
	{
		client.Send(net::NewBlocks{ .blocks = TakeUntoldBlocks() });
	}
}

void Server::SendChunks()
{
	if (isReady == false)
	{
		return;
	}

	// Before the chunks that may have them.
	SendNewBlocks();

	if (chunks.GetBox() != sentArea)
	{
		sentArea = chunks.GetBox();
		client.Send(net::TerrainArea{ .box = sentArea, .stillToCome = static_cast<uint32_t>(chunks.GetWaitingCount()) });
	}

	// A chunk that is all air is not kept
	static const std::array<world::BlockEntry, world::chunkBlockCount> air{};

	const size_t waiting = chunks.GetWaitingCount();
	isFilling = waiting > 0 && (isFilling || static_cast<int64_t>(waiting) * 4 >= sentArea.GetCount());

	std::vector<world::LoadedChunk> taken = chunks.TakeLoaded(isFilling ? mostChunksSentFilling : mostChunksSent);

	for (size_t index = 0; index < taken.size(); ++index)
	{
		const world::Chunk* const chunk = world.terrain.FindChunk(taken[index].coord);

		net::ChunkBlocks message;
		message.coord = taken[index].coord;
		message.stillToCome = static_cast<uint32_t>(chunks.GetWaitingCount() + taken.size() - index - 1);
		message.packed = std::move(taken[index].packed);

		// Only when nobody has yet, or the chunk has changed since
		if (message.packed.empty() || taken[index].revision != (chunk != nullptr ? chunk->revision : 0))
		{
			world::PackChunk(chunk != nullptr ? chunk->blocks : air, message.packed);
		}

		client.Send(std::move(message));
	}
}

void Server::SendEntities()
{
	SendNewBlocks();

	if (isReady)
	{
		net::Entities message;
		message.tick = world.entities.GetTick();
		message.player = player.controlled;
		message.held = player.held;
		message.character = world.entities.GetCharacterState(player.controlled);
		world.entities.CollectChanges(knownTick, message.changes);
		client.Send(std::move(message));
	}

	// Whoever joins later is told of everything there is instead
	world.entities.ForgetDestroyed(isReady ? knownTick : world.entities.GetTick());
}

void Server::ReadMessages()
{
	hasInput = false;
	player.actions.clear();
	actionAllowance = std::min(actionAllowance + ACTIONS_PER_SECOND * world::tickSeconds, MOST_ACTIONS_AT_ONCE);

	net::ToServer message;

	while (client.IsOpen() && client.Receive(message))
	{
		std::visit([this](const auto& in_message)
		{
			if (hasJoined == std::is_same_v<std::remove_cvref_t<decltype(in_message)>, net::Join>)
			{
				Disconnect(hasJoined ? "Asked to join twice" : "Said something before joining");
				return;
			}

			Handle(in_message);
		}, message);
	}
}

void Server::Handle(const net::Join& in_message)
{
	if (in_message.version != net::protocolVersion)
	{
		Disconnect(in_message.version < net::protocolVersion ? "Your game is older than the server" : "Your game is newer than the server");
		return;
	}

	if (std::min({ in_message.viewSize.x, in_message.viewSize.y, in_message.viewSize.z }) < leastView)
	{
		Disconnect("Your game has room for too little terrain");
		return;
	}

	hasJoined = true;
	viewSize = {
		std::min(in_message.viewSize.x, mostView.x),
		std::min(in_message.viewSize.y, mostView.y),
		std::min(in_message.viewSize.z, mostView.z),
	};

	client.Send(net::Welcome{ .tick = world.tick, .blocks = TakeUntoldBlocks(), .canFly = IsOwner() });
	SOLAR_LOG_INFO(NETWORK, "A player has joined");
}

void Server::Handle(const net::Ready&)
{
	if (isReady)
	{
		return;
	}

	isReady = true;
	sentArea = {};
	knownTick = 0;
	chunks.HandOnAll(world.terrain);
}

void Server::Handle(const net::PlayerInput& in_message)
{
	player::Input input = in_message.input;
	input.forward = std::clamp(input.forward, -1.0f, 1.0f);
	input.right = std::clamp(input.right, -1.0f, 1.0f);
	input.cursorOnBlock = input.cursorOnBlock && world::IsInWorld(input.cursorPoint) && world::IsInWorld(input.cursorNormal);
	input.cursorEntity = world.entities.IsAlive(input.cursorEntity) ? input.cursorEntity : world::Entity{};

	// Several arrive at once when the connection is uneven. The last says which way to go, but a jump in any counts
	input.jump = input.jump || (hasInput && player.input.jump);

	player.input = input;
	hasInput = true;
}

void Server::Handle(const net::PlayerAction& in_message)
{
	if (actionAllowance < 1.0)
	{
		return;
	}

	actionAllowance -= 1.0;

	player::Action action = in_message.action;
	action.isOnBlock = action.isOnBlock && world::IsInWorld(ToMeters(action.block)) &&
		world::IsInWorld(ToMeters(action.beside));

	// Only after both are known to be in the world, or the subtraction could overflow.
	if (action.isOnBlock)
	{
		const int64_t steps = std::abs(action.beside.x - action.block.x) + std::abs(action.beside.y - action.block.y) +
			std::abs(action.beside.z - action.block.z);
		action.isOnBlock = steps == 1;
	}

	player.actions.push_back(action);
}

void Server::Handle(const net::Teleport& in_message)
{
	if (IsOwner() == false || world::IsInWorld(in_message.position) == false)
	{
		return;
	}

	world.entities.Teleport(player.controlled, { .position = in_message.position, .rotation = world.entities.GetTransform(player.controlled).rotation });
}

void Server::Handle(const net::Watch& in_message)
{
	watched.reset();

	if (IsOwner() && in_message.isElsewhere && world::IsInWorld(in_message.position))
	{
		watched = in_message.position;
	}
}

void Server::Handle(const net::GotEntities& in_message)
{
	// They can overtake each other, and one from the future is nonsense
	knownTick = std::max(knownTick, std::min(in_message.tick, world.entities.GetTick()));
}

void Server::Handle(const net::RemakeTerrain&)
{
	if (IsOwner())
	{
		chunks.ReloadAll();
	}
}

void Server::Handle(const net::Ping& in_message)
{
	client.Send(net::Pong{ .number = in_message.number });
}

void Server::Handle(const net::RunCommand& in_message)
{
	if (commandAllowance < 1.0)
	{
		if (wasToldToSlowDown == false)
		{
			client.Send(net::CommandReply{ .kind = commands::ReplyKind::REFUSAL, .text = "That was too many commands at once, so some were ignored" });
		}

		wasToldToSlowDown = true;
		return;
	}

	wasToldToSlowDown = false;
	commandAllowance -= 1.0;
	playerLines.push_back(in_message.text);
}

void Server::Disconnect(std::string_view in_reason)
{
	SOLAR_LOG_WARN(NETWORK, "Disconnected a player: {}", in_reason);
	client.Send(net::Goodbye{ .reason = std::string(in_reason) });
	client.Close();

	// Whatever else it sent is never read
	client = {};
	hasJoined = false;
	isReady = false;
	watched.reset();
	player.input = {};
	player.actions.clear();
	access = commands::Access::EVERYONE;
	playerLines.clear();
	toldCommands = 0;
}
}
