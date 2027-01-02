#pragma once

#include "solar/world/Block.hpp"
#include "world/ChunkBox.hpp"
#include "world/ChunkGenerator.hpp"
#include "world/Terrain.hpp"

#include <cstddef>
#include <deque>
#include <cstdint>
#include <memory>
#include <unordered_set>
#include <vector>

namespace solar::world
{
struct LoadedChunk
{
	ChunkCoord coord;

	// As PackChunk makes it, from the blocks the chunk had at this revision, which is 0 for one of air. Empty if it has not
	// been packed yet
	std::vector<uint8_t> packed;
	uint64_t revision = 0;
};

// The server's half of streaming terrain: has the generator make whatever chunks are wanted, a column
// at a time with the nearest first, on threads of its own so that nothing waits for it. It knows nothing of
// drawing, which is up to whoever asked for them, and has to be handed each one that is made.
//
// The rows of chunks near the player are always made. Further up and down, a chunk is only made once one beside it is
// known to have a way through, as it cannot be seen otherwise. That spares all the rock under the ground.
//
// There is one box while there is one player
class ChunkLoader
{
public:
	// The chunks that are wanted, and the one to load around. What is in the box already stays, and what
	// has left it is dropped, to be made again from the seed if it comes back.
	// One that has been edited is put back as it was instead
	void SetWanted(const ChunkBox& in_box, const ChunkCoord& in_centre, Terrain& inout_terrain);

	// Makes every chunk again with these, which are copies of one module to use on a thread each
	void SetGenerators(std::vector<std::unique_ptr<ModuleGenerator>> in_generators);

	// Makes every chunk there is again, but for the edited ones. Each is there as it was until it is replaced
	void ReloadAll();

	// Puts the chunks that have been made since the last call where they belong, and asks for more
	void Load(Terrain& inout_terrain);

	const ChunkBox& GetBox() const
	{
		return box;
	}

	// The next of the chunks that have been loaded but not handed on yet, at most in_most of them
	std::vector<LoadedChunk> TakeLoaded(size_t in_most);

	// Has a chunk handed on next, as its blocks have changed.
	void HandOnChanged(const ChunkCoord& in_chunk, Terrain& inout_terrain);

	// Has every chunk there already is handed on again, in the same order, for somebody who has none of them
	void HandOnAll(const Terrain& in_terrain);

	// How many chunks are still to be handed on, whether or not they have been made
	size_t GetWaitingCount() const;

private:
	// Has a chunk made or put back, if it is in the box and that has not been done yet.
	void Want(const ChunkCoord& in_chunk, Terrain& inout_terrain);

	// Wants the chunks beside one that is there now, if it can be seen through.
	void WantBeyond(const ChunkCoord& in_chunk, Terrain& inout_terrain);

	// Empty until something is wanted
	ChunkBox box;
	ChunkCoord centre;

	// Every chunk that has been wanted since it came into the box, whether or not it is there yet.
	std::unordered_set<ChunkCoord, ChunkCoordHash> wanted;

	// Those of them that are there and have a way through.
	std::unordered_set<ChunkCoord, ChunkCoordHash> open;

	// Chunks still to ask for, last to first so the next is taken off the back
	std::vector<ChunkCoord> pending;
	bool needsSort = false;

	// Chunks that have been asked for and are not back yet. One may have left the box since
	std::unordered_set<ChunkCoord, ChunkCoordHash> asked;

	// Made but not handed on yet, in the order they will be. Each is in here once at most
	std::deque<LoadedChunk> loaded;

	ChunkGenerator generator;
};
}
