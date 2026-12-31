#pragma once

// Everything a client and a server say to each other. A message is a plain struct with a name and the lane it goes
// by, and is sent by adding it to one of the two lists at the end.
//
// A message is only known to be well formed. Whether what it asks for makes sense, and is allowed, is up to
// whoever receives it

#include "net/Connection.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/player/Player.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace solar::net
{
	// Changed whenever a message is, so that two builds that would misunderstand each other say so instead
	inline constexpr uint32_t protocolVersion = 1;

	// --- To the server ---

	// Has to come first
	struct Join
	{
		static constexpr std::string_view name = "Join";
		static constexpr Lane lane = Lane::ORDERED;

		uint32_t version = protocolVersion;
	};

	// What the player asks for in one tick. In order rather than loose so that no press of a key is ever lost.
	// Goes once walking is worked out on the player's own machine
	struct PlayerInput
	{
		static constexpr std::string_view name = "Player input";
		static constexpr Lane lane = Lane::ORDERED;

		player::Input input;
	};

	// Asks to be somewhere else at once, facing the same way
	struct Teleport
	{
		static constexpr std::string_view name = "Teleport";
		static constexpr Lane lane = Lane::ORDERED;

		DVec3 position;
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

	// --- To a client ---

	// The answer to Join. Nothing else is sent before it
	struct Welcome
	{
		static constexpr std::string_view name = "Welcome";
		static constexpr Lane lane = Lane::ORDERED;

		uint64_t tick = 0;
	};

	// Why the server is about to close the connection, for the player to read
	struct Goodbye
	{
		static constexpr std::string_view name = "Goodbye";
		static constexpr Lane lane = Lane::ORDERED;

		std::string reason;
	};

	struct Pong
	{
		static constexpr std::string_view name = "Pong";
		static constexpr Lane lane = Lane::LOOSE;

		uint32_t number = 0;
	};

	// A message's place in its list is how it is told apart on the way
	using ToServer = std::variant<Join, PlayerInput, Teleport, RemakeTerrain, Ping>;
	using ToClient = std::variant<Welcome, Goodbye, Pong>;

	// Replaces what is in out_bytes
	void Encode(const ToServer& in_message, std::vector<uint8_t>& out_bytes);
	void Encode(const ToClient& in_message, std::vector<uint8_t>& out_bytes);

	// False if the bytes are not exactly one message
	[[nodiscard]] bool Decode(std::span<const uint8_t> in_bytes, ToServer& out_message);
	[[nodiscard]] bool Decode(std::span<const uint8_t> in_bytes, ToClient& out_message);
}
