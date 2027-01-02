#pragma once

// Everything a client and a server say to each other. A message is a plain struct with a name and the lane it goes
// by, and is sent by adding it to one of the two lists at the end.
//
// A message is only known to be well formed. Whether what it asks for makes sense, and is allowed, is up to
// whoever receives it

#include "net/Connection.hpp"
#include "solar/commands/CommandInfo.hpp"
#include "solar/commands/Commands.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/player/Player.hpp"
#include "world/ChunkBox.hpp"
#include "world/EntityStore.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace solar::net
{
// Changed whenever a message is, so that two builds that would misunderstand each other say so instead
inline constexpr uint32_t protocolVersion = 9;

// --- To the server ---

// Has to come first
struct Join
{
	static constexpr std::string_view name = "Join";
	static constexpr Lane lane = Lane::ORDERED;

	uint32_t version = protocolVersion;

	// How many chunks along each side it has room for
	world::ChunkCoord viewSize;
};

// Everything the welcome named has been loaded. The world is only sent after this, since a lane of its own could
// otherwise bring some of it before the welcome that says what it means
struct Ready
{
	static constexpr std::string_view name = "Ready";
	static constexpr Lane lane = Lane::ORDERED;
};

// What the player asks for in one tick. In order rather than loose so that no press of a key is ever lost.
// Goes once walking is worked out on the player's own machine
struct PlayerInput
{
	static constexpr std::string_view name = "Player input";
	static constexpr Lane lane = Lane::ORDERED;

	player::Input input;
};

// Something the player did once, such as a click.
struct PlayerAction
{
	static constexpr std::string_view name = "Player action";
	static constexpr Lane lane = Lane::ORDERED;

	player::Action action;
};

// Asks to be somewhere else at once, facing the same way
struct Teleport
{
	static constexpr std::string_view name = "Teleport";
	static constexpr Lane lane = Lane::ORDERED;

	DVec3 position;
};

// Asks for the terrain around somewhere other than the player, as a camera flying by itself needs
struct Watch
{
	static constexpr std::string_view name = "Watch";
	static constexpr Lane lane = Lane::ORDERED;

	bool isElsewhere = false;
	DVec3 position;
};

// The last Entities that has arrived, so that the server need not repeat what was in it. One that is lost does no harm, as
// the next says the same and more
struct GotEntities
{
	static constexpr std::string_view name = "Got entities";
	static constexpr Lane lane = Lane::LOOSE;

	uint64_t tick = 0;
};

// Asks for all of the terrain to be made again
struct RemakeTerrain
{
	static constexpr std::string_view name = "Remake terrain";
	static constexpr Lane lane = Lane::ORDERED;
};

// Answered with a Pong of the same number, to time how long that takes
struct Ping
{
	static constexpr std::string_view name = "Ping";
	static constexpr Lane lane = Lane::LOOSE;

	uint32_t number = 0;
};

// Something the player typed for the server to do. What comes of it is told in CommandReply
struct RunCommand
{
	static constexpr std::string_view name = "Run command";
	static constexpr Lane lane = Lane::ORDERED;

	std::string text;
};

// --- To a client ---

// What a client has to know about a kind of block. What it looks like is in the client's own files
struct BlockKind
{
	std::string name;
	bool isSolid = true;

	// As in world::BlockDefinition.
	bool isMissing = false;
};

// The answer to Join. Nothing else is sent before it
struct Welcome
{
	static constexpr std::string_view name = "Welcome";
	static constexpr Lane lane = Lane::ORDERED;

	uint64_t tick = 0;

	// Every kind of block but air, in the order of their numbers from 1. A block is a number everywhere else
	std::vector<BlockKind> blocks;

	// Whether the player may leave their character and fly about. The server decides what it sends either way.
	bool canFly = false;
};

// Variations of blocks that something has used for the first time. They take the next numbers, in order.
// In the lane of the terrain, as the chunks after it may have them.
struct NewBlocks
{
	static constexpr std::string_view name = "New blocks";
	static constexpr Lane lane = Lane::TERRAIN;

	std::vector<BlockKind> blocks;
};

// Why the server is about to close the connection, for the player to read
struct Goodbye
{
	static constexpr std::string_view name = "Goodbye";
	static constexpr Lane lane = Lane::ORDERED;

	std::string reason;
};

// The chunks the client has from now on. It forgets the ones outside, and is sent those it lacks
struct TerrainArea
{
	static constexpr std::string_view name = "Terrain area";
	static constexpr Lane lane = Lane::TERRAIN;

	world::ChunkBox box;

	// How many chunks will follow. Only for showing how far along it is
	uint32_t stillToCome = 0;
};

// Everything in one chunk, in the lane of the area it belongs to so that the two never pass each other
struct ChunkBlocks
{
	static constexpr std::string_view name = "Chunk";
	static constexpr Lane lane = Lane::TERRAIN;

	world::ChunkCoord coord;

	uint32_t stillToCome = 0;

	// As world::PackChunk makes it
	std::vector<uint8_t> packed;
};

// Every entity that has changed since the last of these the client is known to have, once a tick. Nothing waits for one
// that is lost, since the next has all that was in it
struct Entities
{
	static constexpr std::string_view name = "Entities";
	static constexpr Lane lane = Lane::LOOSE;

	// How many ticks the world has been through
	uint64_t tick = 0;
	world::EntityChanges changes;

	// The one the client's own player controls, and how it is moving. Goes once walking is worked out on their machine
	world::Entity player;
	world::CharacterState character;

	// The block they hold.
	world::BlockEntry held;
};

struct Pong
{
	static constexpr std::string_view name = "Pong";
	static constexpr Lane lane = Lane::LOOSE;

	uint32_t number = 0;
};

struct CommandReply
{
	static constexpr std::string_view name = "Command reply";
	static constexpr Lane lane = Lane::ORDERED;

	commands::ReplyKind kind = commands::ReplyKind::ANSWER;
	std::string text;
};

// Every command the player may use, and again whenever that changes. Only for showing them, as the server checks each
// that is sent
struct CommandList
{
	static constexpr std::string_view name = "Command list";
	static constexpr Lane lane = Lane::ORDERED;

	std::vector<commands::CommandInfo> commands;
};

// A message's place in its list is how it is told apart on the way
using ToServer = std::variant<
	Join,
	Ready,
	PlayerInput,
	Teleport,
	Watch,
	GotEntities,
	RemakeTerrain,
	Ping,
	RunCommand,
	PlayerAction>;
using ToClient = std::variant<
	Welcome, Goodbye, TerrainArea, ChunkBlocks, Entities, Pong, CommandReply, CommandList, NewBlocks
>;

// Replaces what is in out_bytes
void Encode(const ToServer& in_message, std::vector<uint8_t>& out_bytes);
void Encode(const ToClient& in_message, std::vector<uint8_t>& out_bytes);

// False if the bytes are not exactly one message
[[nodiscard]] bool Decode(std::span<const uint8_t> in_bytes, ToServer& out_message);
[[nodiscard]] bool Decode(std::span<const uint8_t> in_bytes, ToClient& out_message);
}
