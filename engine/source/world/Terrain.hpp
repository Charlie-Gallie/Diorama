#pragma once

#include "solar/world/Block.hpp"
#include "world/BlockTypes.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace solar::world
{
struct ChunkCoordHash
{
	size_t operator()(const ChunkCoord& in_coord) const
	{
		uint64_t hash = static_cast<uint64_t>(in_coord.x) * 0x9E3779B97F4A7C15ull;
		hash ^= static_cast<uint64_t>(in_coord.y) * 0xC2B2AE3D27D4EB4Full + (hash << 6) + (hash >> 2);
		hash ^= static_cast<uint64_t>(in_coord.z) * 0x165667B19E3779F9ull + (hash << 6) + (hash >> 2);

		return static_cast<size_t>(hash);
	}
};

struct Chunk
{
	std::array<BlockEntry, chunkBlockCount> blocks{};

	// Different after every change, so anything holding a copy can tell it is stale. No two chunks ever
	// share one, so one that is dropped and made again does not pass for what it was
	uint64_t revision = 0;
};

// The chunk a block is in
ChunkCoord ChunkOf(int64_t in_x, int64_t in_y, int64_t in_z);

// Every resident chunk of terrain. Deliberately plain: a map of whole chunks, with no compression or
// per-chunk palettes yet
class Terrain
{
public:
	// The block types have to outlive this
	explicit Terrain(const BlockTypes& in_blockTypes);

	Terrain(const Terrain&) = delete;
	Terrain& operator=(const Terrain&) = delete;

	const BlockTypes& GetBlockTypes() const
	{
		return blockTypes;
	}

	// Positions are in whole blocks. Setting a block creates its chunk if it does not exist yet,
	// and a block in a chunk that does not exist reads as air.
	// A chunk that has had a block set is edited from then on, and is kept when it is removed.
	void SetBlock(int64_t in_x, int64_t in_y, int64_t in_z, BlockEntry in_entry);
	BlockEntry GetBlock(int64_t in_x, int64_t in_y, int64_t in_z) const;

	// Whether a block stops whatever walks into it
	bool IsSolid(int64_t in_x, int64_t in_y, int64_t in_z) const
	{
		return blockTypes.Get(BlockTypeOf(GetBlock(in_x, in_y, in_z))).isSolid;
	}

	// Replaces a whole chunk. One that is all air is only remembered as that, since a chunk that does not
	// exist reads as air anyway. in_blocks has to hold chunkBlockCount entries
	void SetChunk(const ChunkCoord& in_coord, std::span<const BlockEntry> in_blocks);

	// Forgets a chunk, which then reads as air. Streaming drops chunks this way once nobody is near
	void RemoveChunk(const ChunkCoord& in_coord);

	bool IsEdited(const ChunkCoord& in_coord) const
	{
		return edited.contains(in_coord);
	}

	// Puts an edited chunk back as it was when it was removed. False if it was never edited.
	[[nodiscard]] bool TryRestoreChunk(const ChunkCoord& in_coord);

	// Has a chunk that was edited before, as PackChunk makes it, put back once it is wanted.
	void AddEdited(const ChunkCoord& in_coord, std::vector<uint8_t> in_packed);

	// An edited chunk as PackChunk makes it, whether or not it is here.
	std::vector<uint8_t> PackEdited(const ChunkCoord& in_coord) const;

	// The edited chunks that have had blocks set since the last call, each of them once.
	// Unlike those of TakeChanged, they may have gone meanwhile.
	std::unordered_set<ChunkCoord, ChunkCoordHash> TakeUnsaved();

	// The chunks that have had blocks set since the last call, each of them once.
	std::vector<ChunkCoord> TakeChanged();

	// Null for one that is all air, and for one that is not here
	const Chunk* FindChunk(const ChunkCoord& in_coord) const;

	// Whether what is in a chunk is known, so that air there is really air and not something still to come
	bool HasChunk(const ChunkCoord& in_coord) const;

	// Calls in_function(coord, chunk) for every resident chunk, in no particular order
	template <typename Function>
	void ForEachChunk(Function&& in_function) const
	{
		for (const auto& [coord, chunk] : chunks)
		{
			in_function(coord, *chunk);
		}
	}

private:
	// Somewhere to put a chunk, with whatever blocks were last there
	std::unique_ptr<Chunk> MakeChunk();

	// Takes a chunk out, and keeps its memory for the next one
	void DropChunk(const ChunkCoord& in_coord);

	const BlockTypes& blockTypes;

	// Behind pointers because a chunk is 128 KB and a rehash should not move them
	std::unordered_map<ChunkCoord, std::unique_ptr<Chunk>, ChunkCoordHash> chunks;
	std::unordered_set<ChunkCoord, ChunkCoordHash> airChunks;

	// Every chunk that has been edited, as PackChunk makes it. Empty for one that is here.
	std::unordered_map<ChunkCoord, std::vector<uint8_t>, ChunkCoordHash> edited;
	std::vector<ChunkCoord> changed;
	std::unordered_set<ChunkCoord, ChunkCoordHash> unsaved;

	// Memory from chunks that have gone. Walking drops and adds a whole side of the terrain at once, and handing that back to
	// the system only to ask for it again took several milliseconds
	std::vector<std::unique_ptr<Chunk>> spares;

	uint64_t lastRevision = 0;
};
}
