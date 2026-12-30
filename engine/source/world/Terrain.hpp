#pragma once

#include "solar/world/Block.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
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

	// Every resident chunk of terrain, and the block types it is made of. Deliberately plain: a map of
	// whole chunks, with no compression or per-chunk palettes yet
	class Terrain
	{
	public:
		Terrain();

		Terrain(const Terrain&) = delete;
		Terrain& operator=(const Terrain&) = delete;

		// Gives a name such as "base:stone" a type for this session, or returns the one it already
		// has. Returns air once every type is taken
		[[nodiscard]] BlockType RegisterBlockType(std::string_view in_name);

		// Air for a name nothing has registered
		BlockType FindBlockType(std::string_view in_name) const;

		std::string_view GetBlockTypeName(BlockType in_type) const;
		int GetBlockTypeCount() const { return static_cast<int>(typeNames.size()); }

		// Positions are in whole blocks. Setting a block creates its chunk if it does not exist yet,
		// and a block in a chunk that does not exist reads as air
		void SetBlock(int64_t in_x, int64_t in_y, int64_t in_z, BlockEntry in_entry);
		BlockEntry GetBlock(int64_t in_x, int64_t in_y, int64_t in_z) const;

		// Replaces a whole chunk. One that is all air is only remembered as that, since a chunk that does not
		// exist reads as air anyway. in_blocks has to hold chunkBlockCount entries
		void SetChunk(const ChunkCoord& in_coord, std::span<const BlockEntry> in_blocks);

		// Forgets a chunk, which then reads as air. Streaming drops chunks this way once nobody is near
		void RemoveChunk(const ChunkCoord& in_coord);

		// Null for one that is all air, and for one that is not here
		const Chunk* FindChunk(const ChunkCoord& in_coord) const;

		// Whether what is in a chunk is known, so that air there is really air and not something still to come
		bool HasChunk(const ChunkCoord& in_coord) const;

		void SetSeed(uint64_t in_seed) { seed = in_seed; }
		uint64_t GetSeed() const { return seed; }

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
		// Index 0 is air, so a type is its index here
		std::vector<std::string> typeNames;
		std::unordered_map<std::string, BlockType> typesByName;

		// Behind pointers because a chunk is 128 KB and a rehash should not move them
		std::unordered_map<ChunkCoord, std::unique_ptr<Chunk>, ChunkCoordHash> chunks;
		std::unordered_set<ChunkCoord, ChunkCoordHash> airChunks;

		uint64_t lastRevision = 0;
		uint64_t seed = 0;
	};

	// Makes the terrain the one the terrain functions in solar/world/World.hpp act on, as
	// SetCurrentStore does for entities
	void SetCurrentTerrain(Terrain* in_terrain);

	// The terrain those functions act on. Asserts that there is one
	Terrain& CurrentTerrain();
}
