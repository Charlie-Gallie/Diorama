#pragma once

#include "commands/Registry.hpp"
#include "modules/ModuleRuntime.hpp"
#include "net/Endpoint.hpp"
#include "packages/Package.hpp"
#include "player/LocalPlayer.hpp"
#include "saves/WorldSave.hpp"
#include "solar/commands/Commands.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/core/Error.hpp"
#include "world/BlockTypes.hpp"
#include "world/ChunkLoader.hpp"
#include "world/WorldState.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace solar
{
// The world and the rules it runs by. It draws nothing and knows of no window, so it runs the same
// beside a client in one process as it does by itself on a machine with no screen.
//
// Clients ask for things and are told about the world in messages, and never see the world itself, whether or not they
// are in the same process
class Server
{
public:
	Server() = default;

	// Saves the world first.
	~Server();

	Server(const Server&) = delete;
	Server& operator=(const Server&) = delete;

	// Loads the packages in the order given and starts their modules.
	// The world is kept in in_worldFolder and has the seed if it is new. It is not kept if that is empty.
	[[nodiscard]] Error Initialize(
		std::span<const std::string_view> in_packages,
		uint64_t in_seed,
		const std::string& in_worldFolder = {}
	);

	// Whether what happens to the world is kept.
	bool IsSaving() const
	{
		return save.CanWrite();
	}

	// Somebody to play, and what they may do. Only somebody in this very program can be the owner, whatever is
	// asked for here. There is one until others can join. The connection has to outlive this
	void Connect(net::Connection& inout_connection, commands::Access in_access);

	// Runs something typed where the server was started in the next tick, and answers in the log
	void RunFromTerminal(std::string in_line)
	{
		terminalLines.push_back(std::move(in_line));
	}

	// Whether somebody has told it to
	bool WantsToStop() const
	{
		return wantsToStop;
	}

	// One step of the simulation, world::tickSeconds long, starting with whatever has arrived
	void Tick();

	// Sees to it that the chunks missing around the player are made, and sends those that have been. Kept apart from Tick, as ticks run
	// several at a time to catch up and terrain can wait. Called once a frame beside a client, and once a tick without one
	void LoadChunks();

	const world::WorldState& GetWorld() const
	{
		return world;
	}
	const ModuleRuntime& GetModules() const
	{
		return modules;
	}

private:
	void ReadMessages();

	void Handle(const net::Join& in_message);
	void Handle(const net::Ready& in_message);
	void Handle(const net::PlayerInput& in_message);
	void Handle(const net::PlayerAction& in_message);
	void Handle(const net::Teleport& in_message);
	void Handle(const net::Watch& in_message);
	void Handle(const net::GotEntities& in_message);
	void Handle(const net::RemakeTerrain& in_message);
	void Handle(const net::Ping& in_message);
	void Handle(const net::RunCommand& in_message);

	// Where the terrain is needed: around the player, or wherever the client is looking instead
	DVec3 GetTerrainFocus() const;

	// Whether they may do what only the owner can, for messages that are there for our own tools
	bool IsOwner() const
	{
		return access == commands::Access::OWNER;
	}

	void AddCommands();

	// What the commands in the server itself act on
	world::CallContext MakeContext();

	commands::Asker GetPlayerAsker() const;
	void RunCommands();

	// What the client has to know about every kind of block it has not been told about.
	std::vector<net::BlockKind> TakeUntoldBlocks();

	void SendNewBlocks();
	void SendChunks();
	void SendEntities();

	// Tells the client why, and ends the connection
	void Disconnect(std::string_view in_reason);

	net::ServerEndpoint client;

	// Whether it has asked to join and been let in, and whether any input of its has been read this tick
	bool hasJoined = false;
	bool hasInput = false;

	// Whether it is ready to be told about the world, how much terrain it is given and what it was last told of that
	bool isReady = false;
	world::ChunkCoord viewSize;
	world::ChunkBox sentArea;

	// How many kinds of block it knows, with air.
	int toldBlocks = 1;

	// Whether most of its terrain was missing, and some of it still is
	bool isFilling = false;

	// The last tick it is known to have heard about every entity in
	uint64_t knownTick = 0;

	// Where it is looking, if that is not at the player
	std::optional<DVec3> watched;

	// What the player may do, what they have typed since the last tick, and how many more commands they may send. That many come back
	// with time, so a flood of them costs nothing
	commands::Access access = commands::Access::EVERYONE;
	std::vector<std::string> playerLines;
	double commandAllowance = 0.0;
	bool wasToldToSlowDown = false;

	// How many more actions they may send, which comes back with time as well.
	double actionAllowance = 0.0;

	// Which commands they were last told of
	uint64_t toldCommands = 0;

	std::vector<std::string> terminalLines;
	bool wantsToStop = false;

	// Each is used by what is declared after it, so they are destroyed in the opposite order
	world::BlockTypes blockTypes;
	world::WorldState world{ blockTypes };
	WorldSave save;
	player::LocalPlayer player;
	commands::Registry commands;
	std::vector<Package> packages;
	ModuleRuntime modules;
	world::ChunkLoader chunks;

	// The module that makes the terrain, and which build of it made what there is. A new build makes it
	// all again, so saving the generator changes the world on screen
	std::string_view generator;
	uint64_t generatorBuild = 0;
};
}
