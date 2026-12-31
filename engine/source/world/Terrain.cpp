#include "world/Terrain.hpp"

#include "solar/core/Assert.hpp"

#include <algorithm>

namespace solar::world
{
	namespace
	{
		// Rounds towards negative infinity, so block -1 is in chunk -1 rather than chunk 0
		int64_t FloorDivide(int64_t in_value, int64_t in_divisor)
		{
			const int64_t quotient = in_value / in_divisor;

			return (in_value % in_divisor != 0 && in_value < 0) ? quotient - 1 : quotient;
		}

		struct BlockLocation
		{
			ChunkCoord chunk;
			int index = 0;
		};

		BlockLocation Locate(int64_t in_x, int64_t in_y, int64_t in_z)
		{
			BlockLocation location;
			location.chunk = ChunkOf(in_x, in_y, in_z);

			const int x = static_cast<int>(in_x - location.chunk.x * chunkBlocks);
			const int y = static_cast<int>(in_y - location.chunk.y * chunkBlocks);
			const int z = static_cast<int>(in_z - location.chunk.z * chunkBlocks);

			location.index = ChunkBlockIndex(x, y, z);

			return location;
		}
	}

	ChunkCoord ChunkOf(int64_t in_x, int64_t in_y, int64_t in_z)
	{
		return { FloorDivide(in_x, chunkBlocks), FloorDivide(in_y, chunkBlocks), FloorDivide(in_z, chunkBlocks) };
	}

	Terrain::Terrain(const BlockTypes& in_blockTypes) :
		blockTypes(in_blockTypes)
	{
	}

	void Terrain::SetBlock(int64_t in_x, int64_t in_y, int64_t in_z, BlockEntry in_entry)
	{
		const BlockLocation location = Locate(in_x, in_y, in_z);

		std::unique_ptr<Chunk>& chunk = chunks[location.chunk];

		if (chunk == nullptr)
		{
			chunk = std::make_unique<Chunk>();
		}

		if (chunk->blocks[location.index] != in_entry)
		{
			chunk->blocks[location.index] = in_entry;
			chunk->revision = ++lastRevision;
		}
	}

	BlockEntry Terrain::GetBlock(int64_t in_x, int64_t in_y, int64_t in_z) const
	{
		const BlockLocation location = Locate(in_x, in_y, in_z);
		const Chunk* const chunk = FindChunk(location.chunk);

		return chunk != nullptr ? chunk->blocks[location.index] : MakeBlock(airBlock);
	}

	void Terrain::SetChunk(const ChunkCoord& in_coord, std::span<const BlockEntry> in_blocks)
	{
		SOLAR_ASSERT(in_blocks.size() == chunkBlockCount, "A chunk is {} blocks, not {}", chunkBlockCount, in_blocks.size());

		const bool isAir = std::all_of(in_blocks.begin(), in_blocks.end(), [](BlockEntry in_entry)
		{
			return BlockTypeOf(in_entry) == airBlock;
		});

		if (isAir)
		{
			chunks.erase(in_coord);
			airChunks.insert(in_coord);
			return;
		}

		airChunks.erase(in_coord);

		std::unique_ptr<Chunk>& chunk = chunks[in_coord];

		if (chunk == nullptr)
		{
			chunk = std::make_unique<Chunk>();
		}

		std::copy(in_blocks.begin(), in_blocks.end(), chunk->blocks.begin());
		chunk->revision = ++lastRevision;
	}

	void Terrain::RemoveChunk(const ChunkCoord& in_coord)
	{
		chunks.erase(in_coord);
		airChunks.erase(in_coord);
	}

	bool Terrain::HasChunk(const ChunkCoord& in_coord) const
	{
		return chunks.contains(in_coord) || airChunks.contains(in_coord);
	}

	const Chunk* Terrain::FindChunk(const ChunkCoord& in_coord) const
	{
		const auto found = chunks.find(in_coord);

		return found != chunks.end() ? found->second.get() : nullptr;
	}
}
