#include "world/ChunkLoader.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>
#include <utility>

namespace solar::world
{
namespace
{
// Which of two chunks comes first: a column at a time, as most generators work out something for a whole column and can
// then use it for every chunk in it. The nearest column first, and the nearest chunk first within one
bool ComesBefore(const ChunkCoord& in_a, const ChunkCoord& in_b, const ChunkCoord& in_centre)
{
	const auto placeOf = [&in_centre](const ChunkCoord& in_chunk)
	{
		const int64_t x = in_chunk.x - in_centre.x;
		const int64_t y = in_chunk.y - in_centre.y;
		const int64_t z = in_chunk.z - in_centre.z;

		// Columns that are as near as each other still have to be told apart, or their chunks would be mixed
		return std::tuple(x * x + z * z, x, z, y * y, y);
	};

	return placeOf(in_a) < placeOf(in_b);
}

// The rows of chunks that are made whatever is in them, counted from the one the player is in.
// The client looks for rooms this far up and down.
constexpr int64_t ROWS_BELOW = 1;
constexpr int64_t ROWS_ABOVE = 2;

// Whether anything might be seen through a chunk, which is so unless it is solid all through.
bool HasWayThrough(const Terrain& in_terrain, const ChunkCoord& in_chunk)
{
	const Chunk* const chunk = in_terrain.FindChunk(in_chunk);
	const BlockTypes& types = in_terrain.GetBlockTypes();

	return chunk == nullptr || std::any_of(chunk->blocks.begin(), chunk->blocks.end(), [&types](BlockEntry in_entry)
	{
		return types.Get(BlockTypeOf(in_entry)).isSolid == false;
	});
}
}

void ChunkLoader::Want(const ChunkCoord& in_chunk, Terrain& inout_terrain)
{
	if (box.Contains(in_chunk) == false || wanted.insert(in_chunk).second == false)
	{
		return;
	}

	if (inout_terrain.TryRestoreChunk(in_chunk))
	{
		loaded.push_back({ .coord = in_chunk });
		WantBeyond(in_chunk, inout_terrain);
		return;
	}

	// One that was asked for before it left the box is still on its way.
	if (asked.contains(in_chunk) == false)
	{
		pending.push_back(in_chunk);
		needsSort = true;
	}
}

void ChunkLoader::WantBeyond(const ChunkCoord& in_chunk, Terrain& inout_terrain)
{
	if (HasWayThrough(inout_terrain, in_chunk) == false)
	{
		open.erase(in_chunk);
		return;
	}

	open.insert(in_chunk);

	Want({ in_chunk.x - 1, in_chunk.y, in_chunk.z }, inout_terrain);
	Want({ in_chunk.x + 1, in_chunk.y, in_chunk.z }, inout_terrain);
	Want({ in_chunk.x, in_chunk.y - 1, in_chunk.z }, inout_terrain);
	Want({ in_chunk.x, in_chunk.y + 1, in_chunk.z }, inout_terrain);
	Want({ in_chunk.x, in_chunk.y, in_chunk.z - 1 }, inout_terrain);
	Want({ in_chunk.x, in_chunk.y, in_chunk.z + 1 }, inout_terrain);
}

void ChunkLoader::SetWanted(const ChunkBox& in_box, const ChunkCoord& in_centre, Terrain& inout_terrain)
{
	if (in_box == box && in_centre == centre)
	{
		return;
	}

	centre = in_centre;
	needsSort = true;

	if (in_box != box)
	{
		box = in_box;

		const auto hasLeft = [this](const ChunkCoord& in_chunk)
		{
			return box.Contains(in_chunk) == false;
		};
		std::erase_if(pending, hasLeft);
		std::erase_if(open, hasLeft);
		std::erase_if(loaded, [&](const LoadedChunk& in_loaded)
		{
			return hasLeft(in_loaded.coord);
		});
		std::erase_if(wanted, [&](const ChunkCoord& in_chunk)
		{
			const bool isGone = hasLeft(in_chunk);

			if (isGone)
			{
				inout_terrain.RemoveChunk(in_chunk);
			}

			return isGone;
		});

		// What can be seen from what is still there. A copy, as more may open up meanwhile.
		const std::vector<ChunkCoord> stillOpen(open.begin(), open.end());

		for (const ChunkCoord& chunk : stillOpen)
		{
			WantBeyond(chunk, inout_terrain);
		}
	}

	ForEachIn(box, [&](const ChunkCoord& in_chunk)
	{
		if (in_chunk.y >= centre.y - ROWS_BELOW && in_chunk.y <= centre.y + ROWS_ABOVE)
		{
			Want(in_chunk, inout_terrain);
		}
	});
}

void ChunkLoader::SetGenerators(std::vector<std::unique_ptr<ModuleGenerator>> in_generators)
{
	generator.SetGenerators(std::move(in_generators));
	ReloadAll();
}

void ChunkLoader::ReloadAll()
{
	generator.Cancel();
	asked.clear();

	pending.assign(wanted.begin(), wanted.end());

	needsSort = true;
}

void ChunkLoader::Load(Terrain& inout_terrain)
{
	for (MadeChunk& chunk : generator.Take())
	{
		asked.erase(chunk.coord);

		// What somebody has built is never replaced by what the generator makes.
		if (wanted.contains(chunk.coord) == false || inout_terrain.IsEdited(chunk.coord))
		{
			continue;
		}

		inout_terrain.SetChunk(chunk.coord, *chunk.blocks);

		const Chunk* const set = inout_terrain.FindChunk(chunk.coord);
		LoadedChunk now{ .coord = chunk.coord, .packed = std::move(chunk.packed), .revision = set != nullptr ? set->revision : 0 };

		const auto before = std::find_if(loaded.begin(), loaded.end(), [&](const LoadedChunk& in_loaded)
		{
			return in_loaded.coord == now.coord;
		});

		if (before != loaded.end())
		{
			*before = std::move(now);
		}
		else
		{
			loaded.push_back(std::move(now));
		}

		WantBeyond(chunk.coord, inout_terrain);
	}

	if (needsSort)
	{
		std::sort(pending.begin(), pending.end(), [this](const ChunkCoord& in_a, const ChunkCoord& in_b)
		{
			return ComesBefore(in_b, in_a, centre);
		});

		needsSort = false;
	}

	for (size_t room = generator.GetRoom(); room > 0 && pending.empty() == false; --room)
	{
		std::vector<ChunkCoord> column;

		while (pending.empty() == false && (column.empty() || (pending.back().x == column.front().x && pending.back().z == column.front().z)))
		{
			column.push_back(pending.back());
			asked.insert(pending.back());
			pending.pop_back();
		}

		generator.Make(std::move(column));
	}
}

std::vector<LoadedChunk> ChunkLoader::TakeLoaded(size_t in_most)
{
	const auto end = loaded.begin() + static_cast<std::ptrdiff_t>(std::min(in_most, loaded.size()));
	std::vector<LoadedChunk> taken(std::make_move_iterator(loaded.begin()), std::make_move_iterator(end));
	loaded.erase(loaded.begin(), end);

	return taken;
}

void ChunkLoader::HandOnChanged(const ChunkCoord& in_chunk, Terrain& inout_terrain)
{
	if (box.Contains(in_chunk) == false)
	{
		return;
	}

	std::erase_if(loaded, [&](const LoadedChunk& in_loaded)
	{
		return in_loaded.coord == in_chunk;
	});
	loaded.push_front({ .coord = in_chunk });
	WantBeyond(in_chunk, inout_terrain);
}

void ChunkLoader::HandOnAll(const Terrain& in_terrain)
{
	loaded.clear();

	ForEachIn(box, [&](const ChunkCoord& in_chunk)
	{
		if (in_terrain.HasChunk(in_chunk))
		{
			loaded.push_back({ .coord = in_chunk });
		}
	});

	std::sort(loaded.begin(), loaded.end(), [this](const LoadedChunk& in_a, const LoadedChunk& in_b)
	{
		return ComesBefore(in_a.coord, in_b.coord, centre);
	});
}

size_t ChunkLoader::GetWaitingCount() const
{
	const auto isWanted = [this](const ChunkCoord& in_chunk)
	{
		return wanted.contains(in_chunk);
	};

	return pending.size() + loaded.size() + static_cast<size_t>(std::count_if(asked.begin(), asked.end(), isWanted));
}
}
