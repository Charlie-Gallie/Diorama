#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "solar/core/Assert.hpp"
#include "world/ChunkPacking.hpp"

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

// Enough for a side of the terrain in both directions, which is 16 MB
constexpr size_t mostSpares = 128;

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

	if (GetBlock(in_x, in_y, in_z) == in_entry)
	{
		return;
	}

	std::unique_ptr<Chunk>& chunk = chunks[location.chunk];

	if (chunk == nullptr)
	{
		chunk = MakeChunk();
		chunk->blocks.fill(MakeBlock(airBlock));
		airChunks.erase(location.chunk);
	}

	chunk->blocks[location.index] = in_entry;
	chunk->revision = ++lastRevision;
	edited.try_emplace(location.chunk);
	unsaved.insert(location.chunk);

	if (std::find(changed.begin(), changed.end(), location.chunk) == changed.end())
	{
		changed.push_back(location.chunk);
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
		DropChunk(in_coord);
		airChunks.insert(in_coord);
		return;
	}

	airChunks.erase(in_coord);

	std::unique_ptr<Chunk>& chunk = chunks[in_coord];

	if (chunk == nullptr)
	{
		chunk = MakeChunk();
	}

	std::copy(in_blocks.begin(), in_blocks.end(), chunk->blocks.begin());
	chunk->revision = ++lastRevision;
}

void Terrain::RemoveChunk(const ChunkCoord& in_coord)
{
	const auto found = edited.find(in_coord);

	if (found != edited.end() && HasChunk(in_coord))
	{
		found->second = PackEdited(in_coord);
	}

	DropChunk(in_coord);
	airChunks.erase(in_coord);
}

bool Terrain::TryRestoreChunk(const ChunkCoord& in_coord)
{
	const auto found = edited.find(in_coord);

	if (found == edited.end() || found->second.empty())
	{
		return false;
	}

	std::array<BlockEntry, chunkBlockCount> blocks;
	const bool isWhole = UnpackChunk(found->second, blockTypes, blocks);
	SOLAR_ASSERT(isWhole, "A chunk that was packed here has to unpack");

	if (isWhole == false)
	{
		return false;
	}

	SetChunk(in_coord, blocks);
	found->second.clear();

	return true;
}

void Terrain::AddEdited(const ChunkCoord& in_coord, std::vector<uint8_t> in_packed)
{
	SOLAR_ASSERT(HasChunk(in_coord) == false, "A chunk that is here already would not be replaced");

	edited.insert_or_assign(in_coord, std::move(in_packed));
}

std::vector<uint8_t> Terrain::PackEdited(const ChunkCoord& in_coord) const
{
	if (const auto found = edited.find(in_coord); found != edited.end() && found->second.empty() == false)
	{
		return found->second;
	}

	static const std::array<BlockEntry, chunkBlockCount> AIR{};

	const Chunk* const chunk = FindChunk(in_coord);
	std::vector<uint8_t> packed;
	PackChunk(chunk != nullptr ? chunk->blocks : AIR, packed);

	return packed;
}

std::unordered_set<ChunkCoord, ChunkCoordHash> Terrain::TakeUnsaved()
{
	return std::exchange(unsaved, {});
}

std::vector<ChunkCoord> Terrain::TakeChanged()
{
	return std::exchange(changed, {});
}

std::unique_ptr<Chunk> Terrain::MakeChunk()
{
	if (spares.empty())
	{
		return std::make_unique<Chunk>();
	}

	std::unique_ptr<Chunk> chunk = std::move(spares.back());
	spares.pop_back();

	return chunk;
}

void Terrain::DropChunk(const ChunkCoord& in_coord)
{
	const auto found = chunks.find(in_coord);

	if (found == chunks.end())
	{
		return;
	}

	if (spares.size() < mostSpares)
	{
		spares.push_back(std::move(found->second));
	}

	chunks.erase(found);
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
