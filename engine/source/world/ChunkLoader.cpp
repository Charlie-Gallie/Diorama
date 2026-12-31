#include "world/ChunkLoader.hpp"

#include "modules/ModuleRuntime.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <utility>

namespace solar::world
{
	namespace
	{
		// How long one call may spend making chunks, and the same while most of the box is missing. The client
		// has a budget of its own for putting them on the GPU, which costs about twice as much. This is a little
		// more than it needs to keep up with that, so that the client is never the one left waiting
		constexpr double budgetMilliseconds = 1.6;
		constexpr double fillAllBudgetMilliseconds = 7.0;

		int64_t DistanceSquared(const ChunkCoord& in_a, const ChunkCoord& in_b)
		{
			const int64_t x = in_a.x - in_b.x;
			const int64_t y = in_a.y - in_b.y;
			const int64_t z = in_a.z - in_b.z;

			return x * x + y * y + z * z;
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

		const auto hasLeft = [this](const ChunkCoord& in_chunk) { return box.Contains(in_chunk) == false; };
		std::erase_if(pending, hasLeft);
		std::erase_if(loaded, hasLeft);

		ForEachIn(before, [&](const ChunkCoord& in_chunk)
		{
			if (hasLeft(in_chunk))
			{
				inout_terrain.RemoveChunk(in_chunk);
			}
		});

		ForEachIn(box, [&](const ChunkCoord& in_chunk)
		{
			if (before.Contains(in_chunk) == false)
			{
				pending.push_back(in_chunk);
				needsSort = true;
			}
		});

		// A jump far enough that most of the box is new counts too
		isFillingAll = isFillingAll || static_cast<int64_t>(pending.size()) * 2 >= box.GetCount();
	}

	void ChunkLoader::ReloadAll()
	{
		pending.clear();
		ForEachIn(box, [this](const ChunkCoord& in_chunk) { pending.push_back(in_chunk); });

		needsSort = true;
		isFillingAll = pending.empty() == false;
	}

	void ChunkLoader::Load(std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain)
	{
		// Whatever a generator says nothing about is air
		static const std::array<BlockEntry, chunkBlockCount> air{};

		if (needsSort)
		{
			std::sort(pending.begin(), pending.end(), [this](const ChunkCoord& in_a, const ChunkCoord& in_b)
			{
				return DistanceSquared(in_a, centre) > DistanceSquared(in_b, centre);
			});

			needsSort = false;
		}

		const auto start = std::chrono::steady_clock::now();
		const std::chrono::duration<double, std::milli> budget(isFillingAll ? fillAllBudgetMilliseconds : budgetMilliseconds);

		while (pending.empty() == false)
		{
			const ChunkCoord chunk = pending.back();

			// A generator that is not running, or has stopped, leaves the chunk waiting for the next build
			if (inout_modules.GenerateChunk(in_generator, chunk) != Error::NONE)
			{
				return;
			}

			if (inout_terrain.HasChunk(chunk) == false)
			{
				inout_terrain.SetChunk(chunk, air);
			}

			pending.pop_back();

			if (std::find(loaded.begin(), loaded.end(), chunk) == loaded.end())
			{
				loaded.push_back(chunk);
			}

			if (std::chrono::steady_clock::now() - start >= budget)
			{
				break;
			}
		}

		isFillingAll = isFillingAll && pending.empty() == false;
	}

	std::vector<ChunkCoord> ChunkLoader::TakeLoaded(size_t in_most)
	{
		const auto end = loaded.begin() + static_cast<std::ptrdiff_t>(std::min(in_most, loaded.size()));
		std::vector<ChunkCoord> taken(loaded.begin(), end);
		loaded.erase(loaded.begin(), end);

		return taken;
	}

	void ChunkLoader::HandOnAll(const Terrain& in_terrain)
	{
		loaded.clear();

		ForEachIn(box, [&](const ChunkCoord& in_chunk)
		{
			if (in_terrain.HasChunk(in_chunk))
			{
				loaded.push_back(in_chunk);
			}
		});

		std::sort(loaded.begin(), loaded.end(), [this](const ChunkCoord& in_a, const ChunkCoord& in_b)
		{
			return DistanceSquared(in_a, centre) < DistanceSquared(in_b, centre);
		});
	}
}
