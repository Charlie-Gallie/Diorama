#include "world/Terrain.hpp"

#include "solar/core/Log.hpp"

#include <limits>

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
			location.chunk = { FloorDivide(in_x, chunkBlocks), FloorDivide(in_y, chunkBlocks), FloorDivide(in_z, chunkBlocks) };

			const int x = static_cast<int>(in_x - location.chunk.x * chunkBlocks);
			const int y = static_cast<int>(in_y - location.chunk.y * chunkBlocks);
			const int z = static_cast<int>(in_z - location.chunk.z * chunkBlocks);

			location.index = ChunkBlockIndex(x, y, z);

			return location;
		}
	}

	Terrain::Terrain()
	{
		typeNames.emplace_back("air");
		typesByName.emplace("air", airBlock);
	}

	BlockType Terrain::RegisterBlockType(std::string_view in_name)
	{
		const std::string name(in_name);

		if (const auto found = typesByName.find(name); found != typesByName.end())
		{
			return found->second;
		}

		if (typeNames.size() > std::numeric_limits<BlockType>::max())
		{
			SOLAR_LOG_ERR(WORLD, "No block type left for {}, every one of {} is taken", name, typeNames.size());
			return airBlock;
		}

		const BlockType type = static_cast<BlockType>(typeNames.size());

		typeNames.push_back(name);
		typesByName.emplace(name, type);

		return type;
	}

	BlockType Terrain::FindBlockType(std::string_view in_name) const
	{
		const auto found = typesByName.find(std::string(in_name));

		return found != typesByName.end() ? found->second : airBlock;
	}

	std::string_view Terrain::GetBlockTypeName(BlockType in_type) const
	{
		return in_type < typeNames.size() ? std::string_view(typeNames[in_type]) : std::string_view();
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
			++chunk->revision;
		}
	}

	BlockEntry Terrain::GetBlock(int64_t in_x, int64_t in_y, int64_t in_z) const
	{
		const BlockLocation location = Locate(in_x, in_y, in_z);
		const Chunk* const chunk = FindChunk(location.chunk);

		return chunk != nullptr ? chunk->blocks[location.index] : MakeBlock(airBlock);
	}

	const Chunk* Terrain::FindChunk(const ChunkCoord& in_coord) const
	{
		const auto found = chunks.find(in_coord);

		return found != chunks.end() ? found->second.get() : nullptr;
	}
}
