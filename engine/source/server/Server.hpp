#pragma once

#include "modules/ModuleRuntime.hpp"
#include "packages/Package.hpp"
#include "player/LocalPlayer.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/core/Error.hpp"
#include "world/BlockTypes.hpp"
#include "world/ChunkLoader.hpp"
#include "world/WorldState.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace solar
{
	// The world and the rules it runs by. It draws nothing and knows of no window, so it runs the same
	// beside a client in one process as it does by itself on a machine with no screen.
	//
	// For now a client in the same process reads its world directly. That ends once they talk through
	// messages, when each has a world of its own
	class Server
	{
	public:
		Server() = default;

		Server(const Server&) = delete;
		Server& operator=(const Server&) = delete;

		// Loads the packages in the order given and starts their modules
		[[nodiscard]] Error Initialize(std::span<const std::string_view> in_packages, uint64_t in_seed);

		// One step of the simulation, world::tickSeconds long
		void Tick();

		// The chunks the player needs, and the one it is in
		void SetWantedChunks(const world::ChunkBox& in_box, const world::ChunkCoord& in_centre);

		// Makes some of the chunks that are still missing. Kept apart from Tick, as ticks run several at a time
		// to catch up and terrain can wait. Called once a frame beside a client, and once a tick without one
		void LoadChunks();

		// What LoadChunks has loaded since this was last asked
		std::vector<world::ChunkCoord> TakeLoadedChunks() { return chunks.TakeLoaded(); }

		int GetPendingChunkCount() const { return chunks.GetPendingCount(); }
		bool IsFillingAllChunks() const { return chunks.IsFillingAll(); }

		// Makes every chunk again
		void ReloadChunks() { chunks.ReloadAll(); }

		// What the player asks for in the coming tick, and the entity it controls
		void SetPlayerInput(const player::Input& in_input) { player.input = in_input; }
		world::Entity GetPlayer() const { return player.controlled; }

		// Puts the player somewhere at once, facing as it was
		void TeleportPlayer(const DVec3& in_position);

		const world::WorldState& GetWorld() const { return world; }
		const world::BlockTypes& GetBlockTypes() const { return blockTypes; }
		const ModuleRuntime& GetModules() const { return modules; }

	private:
		// Each is used by what is declared after it, so they are destroyed in the opposite order
		world::BlockTypes blockTypes;
		world::WorldState world{ blockTypes };
		player::LocalPlayer player;
		std::vector<Package> packages;
		ModuleRuntime modules;
		world::ChunkLoader chunks;

		// The module that makes the terrain, and which build of it made what there is. A new build makes it
		// all again, so saving the generator changes the world on screen
		std::string_view generator;
		uint64_t generatorBuild = 0;
	};
}
