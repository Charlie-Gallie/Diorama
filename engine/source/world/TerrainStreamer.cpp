#include "world/TerrainStreamer.hpp"

#include "modules/ModuleRuntime.hpp"
#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "solar/world/Block.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace solar::world
{
	namespace
	{
		constexpr double chunkMetres = static_cast<double>(chunkBlocks * blockVoxels) / voxelsPerMetre;

		// How long a frame may spend generating and uploading terrain. A frame always does at least one
		// chunk, so the box keeps filling however slow a chunk is
		constexpr double frameBudgetMilliseconds = 4.0;

		// The same while the whole box is being filled, at startup or after the generator changed. Most of
		// the view is missing then, so finishing sooner matters more than a steady frame rate
		constexpr double fillAllBudgetMilliseconds = 16.0;

		// How far past its middle chunk the focus may go before the box follows, in chunks. Without it,
		// standing on a chunk's edge would move the box back and forth every step
		constexpr double hysteresis = 0.5;

		// How much of the box there always is under and over the focus, in chunks. There is far less of it that way, so it is
		// not kept in the middle but where all of a tall house is there with someone on its ground floor or in its cellar
		constexpr double leastBelow = 1.0;
		constexpr double leastAbove = 1.5;

		int DistanceSquared(const IVec3& in_a, const IVec3& in_b)
		{
			const IVec3 difference = in_a - in_b;
			return difference.x * difference.x + difference.y * difference.y + difference.z * difference.z;
		}
	}

	void TerrainStreamer::Update(const DVec3& in_focus, std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain, Renderer& inout_renderer)
	{
		focus = in_focus;

		const double inChunks[3] = { in_focus.x / chunkMetres, in_focus.y / chunkMetres, in_focus.z / chunkMetres };
		const IVec3 focusChunk(
			static_cast<int>(std::floor(inChunks[0])),
			static_cast<int>(std::floor(inChunks[1])),
			static_cast<int>(std::floor(inChunks[2]))
		);

		size = Renderer::GetTerrainRegionSize();

		// Where the focus belongs in the box, and how far from there it may be before the box follows
		const double places[3] = { size.x / 2 + 0.5, (leastBelow + size.y - leastAbove) / 2.0, size.z / 2 + 0.5 };
		const double slack[3] = { 0.5 + hysteresis, (size.y - leastAbove - leastBelow) / 2.0, 0.5 + hysteresis };

		bool isOutside = hasBox == false;

		for (int axis = 0; axis < 3; ++axis)
		{
			isOutside = isOutside || std::abs(inChunks[axis] - min[axis] - places[axis]) > slack[axis];
		}

		if (isOutside)
		{
			IVec3 newMin;

			for (int axis = 0; axis < 3; ++axis)
			{
				newMin[axis] = static_cast<int>(std::floor(inChunks[axis] - places[axis] + 0.5));
			}

			MoveTo(newMin, inout_terrain, inout_renderer);
		}

		if (regenerateRequested)
		{
			regenerateRequested = false;
			pending.clear();
			QueueBox(min, size);
		}

		if (needsSort || focusChunk != sortedFor)
		{
			std::sort(pending.begin(), pending.end(), [&focusChunk](const IVec3& in_a, const IVec3& in_b)
			{
				return DistanceSquared(in_a, focusChunk) > DistanceSquared(in_b, focusChunk);
			});

			sortedFor = focusChunk;
			needsSort = false;
		}

		GenerateAndUpload(in_generator, inout_modules, inout_terrain, inout_renderer);
	}

	TerrainStreamer::Status TerrainStreamer::GetStatus() const
	{
		return {
			.min = min,
			.size = size,
			.pending = static_cast<int>(pending.size()),
			.focus = focus,

			// The focus can be up to the hysteresis past the far side of the middle chunk before the box
			// follows, so that much less than half the box
			.loadedRadius = (std::min(size.x, size.z) / 2 - 1.0 - hysteresis) * chunkMetres,
			.lastFillMilliseconds = lastFillMilliseconds,
		};
	}

	bool TerrainStreamer::Contains(const IVec3& in_chunk) const
	{
		return glm::all(glm::greaterThanEqual(in_chunk, min)) && glm::all(glm::lessThan(in_chunk, min + size));
	}

	void TerrainStreamer::QueueBox(const IVec3& in_min, const IVec3& in_size)
	{
		for (int z = 0; z < in_size.z; ++z)
		{
			for (int y = 0; y < in_size.y; ++y)
			{
				for (int x = 0; x < in_size.x; ++x)
				{
					pending.push_back(in_min + IVec3(x, y, z));
				}
			}
		}

		needsSort = true;
		isFillingAll = true;

		if (isFilling == false)
		{
			isFilling = true;
			fillStart = std::chrono::steady_clock::now();
		}
	}

	void TerrainStreamer::MoveTo(const IVec3& in_min, Terrain& inout_terrain, Renderer& inout_renderer)
	{
		const IVec3 oldMin = min;
		const bool hadBox = hasBox;

		min = in_min;
		hasBox = true;

		if (inout_renderer.SetTerrainRegion(min) != Error::NONE)
		{
			SOLAR_LOG_ERR(WORLD, "Failed to move the terrain the renderer holds");
		}

		if (hadBox == false)
		{
			QueueBox(min, size);
			return;
		}

		// What left the box is forgotten, and generated again from the seed if it comes back. What came
		// in is queued, and anything still waiting that has left stops waiting
		std::erase_if(pending, [this](const IVec3& in_chunk) { return Contains(in_chunk) == false; });

		bool queued = false;

		for (int z = 0; z < size.z; ++z)
		{
			for (int y = 0; y < size.y; ++y)
			{
				for (int x = 0; x < size.x; ++x)
				{
					const IVec3 left = oldMin + IVec3(x, y, z);

					if (Contains(left) == false)
					{
						inout_terrain.RemoveChunk({ left.x, left.y, left.z });
					}

					const IVec3 arrived = min + IVec3(x, y, z);
					const bool wasInside = glm::all(glm::greaterThanEqual(arrived, oldMin)) && glm::all(glm::lessThan(arrived, oldMin + size));

					if (wasInside == false)
					{
						pending.push_back(arrived);
						queued = true;
					}
				}
			}
		}

		if (queued)
		{
			needsSort = true;

			// A jump far enough that most of the box is new is filled like the whole box
			isFillingAll = isFillingAll || pending.size() * 2 >= static_cast<size_t>(size.x) * size.y * size.z;

			if (isFilling == false)
			{
				isFilling = true;
				fillStart = std::chrono::steady_clock::now();
			}
		}
	}

	void TerrainStreamer::GenerateAndUpload(std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain, Renderer& inout_renderer)
	{
		const auto start = std::chrono::steady_clock::now();

		// A chunk that is all air is not kept, and is sent as this so that whatever the renderer had in its slot goes
		static const std::array<BlockEntry, chunkBlockCount> air{};

		std::vector<IVec3> generated;

		// Uploading comes after generating, so its cost is estimated from the chunks before
		while (pending.empty() == false)
		{
			const std::chrono::duration<double, std::milli> spent = std::chrono::steady_clock::now() - start;

			if (generated.empty() == false && spent.count() + uploadMilliseconds * static_cast<double>(generated.size() + 1) > (isFillingAll ? fillAllBudgetMilliseconds : frameBudgetMilliseconds))
			{
				break;
			}

			const IVec3 coord = pending.back();

			// A generator that is not running, or has stopped, leaves the chunk waiting for the next build
			if (inout_modules.GenerateChunk(in_generator, { coord.x, coord.y, coord.z }) != Error::NONE)
			{
				break;
			}

			// Whatever a generator says nothing about is air
			if (inout_terrain.HasChunk({ coord.x, coord.y, coord.z }) == false)
			{
				inout_terrain.SetChunk({ coord.x, coord.y, coord.z }, air);
			}

			pending.pop_back();
			generated.push_back(coord);
		}

		if (generated.empty() == false)
		{
			std::vector<TerrainChunk> chunks;
			chunks.reserve(generated.size());

			for (const IVec3& coord : generated)
			{
				const Chunk* chunk = inout_terrain.FindChunk({ coord.x, coord.y, coord.z });
				chunks.push_back({ .coord = coord, .blocks = chunk != nullptr ? chunk->blocks.data() : air.data() });
			}

			const auto uploadStart = std::chrono::steady_clock::now();

			if (inout_renderer.SetTerrainChunks(chunks.data(), static_cast<int>(chunks.size())) != Error::NONE)
			{
				SOLAR_LOG_ERR(WORLD, "Failed to hand {} terrain chunks to the renderer", chunks.size());
			}

			// Eased, since chunks of open air cost far less than ones holding the ground
			const std::chrono::duration<double, std::milli> uploaded = std::chrono::steady_clock::now() - uploadStart;
			uploadMilliseconds += (uploaded.count() / static_cast<double>(chunks.size()) - uploadMilliseconds) * 0.25;
		}

		if (isFilling && pending.empty())
		{
			isFilling = false;
			isFillingAll = false;
			lastFillMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - fillStart).count();

			SOLAR_LOG_INFO(WORLD, "Filled the terrain around chunk {} {} {} in {:.0f} ms", min.x + size.x / 2, min.y + size.y / 2, min.z + size.z / 2, lastFillMilliseconds);
		}
	}
}
