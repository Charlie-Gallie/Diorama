#pragma once

#include <cstdint>
#include <future>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/FileLock.hpp"
#include "solar/core/Error.hpp"
#include "solar/world/Block.hpp"
#include "world/Terrain.hpp"

namespace solar
{
namespace world
{
class BlockTypes;
struct WorldState;
}

// Where the world of this name is kept, whichever build of the game asks.
// Empty if there is nowhere, or if the name could not be a folder's.
std::string FindWorldFolder(const char* in_gameName, std::string_view in_worldName);

// Keeps a world in a folder: the seed, and every chunk that somebody has changed.
// The rest is made from the seed again.
//
// The chunks are in files of 64 m along each side, which are written in the background. Each replaces the
// old one once it is whole, and has the names of its own blocks, so it can be read without any other.
class WorldSave
{
public:
	WorldSave() = default;

	WorldSave(const WorldSave&) = delete;
	WorldSave& operator=(const WorldSave&) = delete;

	// Reads the world in the folder, or starts one there with the seed that inout_world has.
	// Every package has to be loaded, and no terrain. An error means that nothing was read.
	//
	// A world that another process has open is read, but CanWrite is false from then on.
	[[nodiscard]] Error Open(std::string in_folder, world::WorldState& inout_world);

	// Writes what has changed every few seconds. Called once a tick.
	void Update(world::WorldState& inout_world);

	// Writes what has changed and waits until that is done.
	[[nodiscard]] Error Save(world::WorldState& inout_world);

	bool CanWrite() const
	{
		return canWrite;
	}

private:
	// By chunk, as PackChunk makes them.
	using Chunks = std::unordered_map<world::ChunkCoord, std::vector<uint8_t>, world::ChunkCoordHash>;
	using Places = std::unordered_set<world::ChunkCoord, world::ChunkCoordHash>;

	[[nodiscard]] Error ReadSettings(world::WorldState& inout_world);
	[[nodiscard]] Error ReadChunks(const std::string& in_name, world::WorldState& inout_world);

	void TakeChanges(world::WorldState& inout_world);

	// Starts writing every file with something new in it.
	void StartWriting(const world::BlockTypes& in_blockTypes);

	// Waits for it. What could not be written is tried again next time.
	[[nodiscard]] Error FinishWriting();

	std::string folder;
	FileLock lock;
	bool canWrite = false;

	// What each file holds, by its place counted in whole files, and those that have changed.
	std::unordered_map<world::ChunkCoord, Chunks, world::ChunkCoordHash> files;
	Places unsaved;

	// Ends with the files that could not be written.
	std::future<Places> writing;
	uint64_t lastSavedTick = 0;
};
}
