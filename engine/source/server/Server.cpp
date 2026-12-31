#include "server/Server.hpp"

#include "solar/core/Log.hpp"

#include <string>
#include <utility>

namespace solar
{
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

	void Server::TeleportPlayer(const DVec3& in_position)
	{
		world.entities.Teleport(player.controlled, { .position = in_position, .rotation = world.entities.GetTransform(player.controlled).rotation });
	}
}
