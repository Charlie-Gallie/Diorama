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
}

void ChunkLoader::SetWanted(const ChunkBox& in_box, const ChunkCoord& in_centre, Terrain& inout_terrain)
{
	needsSort = needsSort || in_centre != centre;
	centre = in_centre;

	if (in_box == box)
	{
		return;
	}

	const ChunkBox before = std::exchange(box, in_box);

	const auto hasLeft = [this](const ChunkCoord& in_chunk)
	{
		return box.Contains(in_chunk) == false;
	};
	std::erase_if(pending, hasLeft);
	std::erase_if(loaded, [&](const LoadedChunk& in_loaded)
	{
		return hasLeft(in_loaded.coord);
	});

	ForEachIn(before, [&](const ChunkCoord& in_chunk)
	{
		if (hasLeft(in_chunk))
		{
			inout_terrain.RemoveChunk(in_chunk);
		}
	});

	ForEachIn(box, [&](const ChunkCoord& in_chunk)
	{
		if (before.Contains(in_chunk) == false && inout_terrain.TryRestoreChunk(in_chunk))
		{
			loaded.push_back({ .coord = in_chunk });
			return;
		}

		// One that was asked for before it left the box is still on its way
		if (before.Contains(in_chunk) == false && asked.contains(in_chunk) == false)
		{
			pending.push_back(in_chunk);
			needsSort = true;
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

	pending.clear();
	ForEachIn(box, [this](const ChunkCoord& in_chunk)
	{
		pending.push_back(in_chunk);
	});

	needsSort = true;
}

void ChunkLoader::Load(Terrain& inout_terrain)
{
	for (MadeChunk& chunk : generator.Take())
	{
		asked.erase(chunk.coord);

		// What somebody has built is never replaced by what the generator makes.
		if (box.Contains(chunk.coord) == false || inout_terrain.IsEdited(chunk.coord))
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

void ChunkLoader::HandOnChanged(const ChunkCoord& in_chunk)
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
		return box.Contains(in_chunk);
	};

	return pending.size() + loaded.size() + static_cast<size_t>(std::count_if(asked.begin(), asked.end(), isWanted));
}
}
