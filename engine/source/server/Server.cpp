#include "server/Server.hpp"

#include "solar/core/Log.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace solar
{
	namespace
	{
		// Further out than anybody could go, and still small enough for every sum done with a position
		constexpr double furthestPosition = 1.0e12;

		bool IsInWorld(const DVec3& in_position)
		{
			return std::abs(in_position.x) <= furthestPosition && std::abs(in_position.y) <= furthestPosition && std::abs(in_position.z) <= furthestPosition;
		}
	}

	Error Server::Initialize(std::span<const std::string_view> in_packages, uint64_t in_seed)
	{
		world.seed = in_seed;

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

		if (const Error error = modules.Initialize(world, player); error != Error::NONE)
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
		modules.Tick();
		world.entities.EndTick();
		++world.tick;
	}

	void Server::SetWantedChunks(const world::ChunkBox& in_box, const world::ChunkCoord& in_centre)
	{
		chunks.SetWanted(in_box, in_centre, world.terrain);
	}

	void Server::LoadChunks()
	{
		const uint64_t build = modules.GetBuildCount(generator);

		if (build != generatorBuild)
		{
			generatorBuild = build;
			chunks.ReloadAll();
		}

		chunks.Load(generator, modules, world.terrain);
	}

	void Server::ReadMessages()
	{
		hasInput = false;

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

		hasJoined = true;
		client.Send(net::Welcome{ .tick = world.tick });
		SOLAR_LOG_INFO(NETWORK, "A player has joined");
	}

	void Server::Handle(const net::PlayerInput& in_message)
	{
		player::Input input = in_message.input;
		input.forward = std::clamp(input.forward, -1.0f, 1.0f);
		input.right = std::clamp(input.right, -1.0f, 1.0f);
		input.cursorOnBlock = input.cursorOnBlock && IsInWorld(input.cursorPoint) && IsInWorld(input.cursorNormal);

		// Several arrive at once when the connection is uneven. The last says which way to go, but a jump in any counts
		input.jump = input.jump || (hasInput && player.input.jump);

		player.input = input;
		hasInput = true;
	}

	void Server::Handle(const net::Teleport& in_message)
	{
		if (IsInWorld(in_message.position) == false)
		{
			return;
		}

		world.entities.Teleport(player.controlled, { .position = in_message.position, .rotation = world.entities.GetTransform(player.controlled).rotation });
	}

	void Server::Handle(const net::RemakeTerrain&)
	{
		chunks.ReloadAll();
	}

	void Server::Handle(const net::Ping& in_message)
	{
		client.Send(net::Pong{ .number = in_message.number });
	}

	void Server::Disconnect(std::string_view in_reason)
	{
		SOLAR_LOG_WARN(NETWORK, "Disconnected a player: {}", in_reason);
		client.Send(net::Goodbye{ .reason = std::string(in_reason) });
		client.Close();

		// Whatever else it sent is never read
		client = {};
		hasJoined = false;
		player.input = {};
	}
}
