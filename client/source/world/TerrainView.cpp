#include "world/TerrainView.hpp"

#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace solar::world
{
	namespace
	{
		constexpr double chunkMetres = static_cast<double>(chunkBlocks * blockVoxels) / voxelsPerMetre;

		// How long a frame may spend handing chunks to the renderer. A frame always does at least one, so the
		// box keeps filling however slow a chunk is
		constexpr double budgetMilliseconds = 2.8;

		// The same while most of the box is missing, at startup or after the generator changed. Finishing
		// sooner matters more than a steady frame rate then
		constexpr double fillAllBudgetMilliseconds = 11.0;

		// How far past its middle chunk the focus may go before the box follows, in chunks. Without it,
		// standing on a chunk's edge would move the box back and forth every step
		constexpr double hysteresis = 0.5;

		// How much of the box there always is under and over the focus, in chunks. There is far less of it that way, so it is
		// not kept in the middle but where all of a tall house is there with someone on its ground floor or in its cellar
		constexpr double leastBelow = 1.0;
		constexpr double leastAbove = 1.5;

		// The renderer counts chunks in 32 bits, which reaches 17 million kilometres
		IVec3 ToRenderer(const ChunkCoord& in_chunk)
		{
			return { static_cast<int>(in_chunk.x), static_cast<int>(in_chunk.y), static_cast<int>(in_chunk.z) };
		}
	}

	void TerrainView::Follow(const DVec3& in_focus, Renderer& inout_renderer)
	{
		focus = in_focus;

		const double inChunks[3] = { in_focus.x / chunkMetres, in_focus.y / chunkMetres, in_focus.z / chunkMetres };
		centre = { static_cast<int64_t>(std::floor(inChunks[0])), static_cast<int64_t>(std::floor(inChunks[1])), static_cast<int64_t>(std::floor(inChunks[2])) };

		const IVec3 size = Renderer::GetTerrainRegionSize();

		// Where the focus belongs in the box, and how far from there it may be before the box follows
		const double places[3] = { size.x / 2 + 0.5, (leastBelow + size.y - leastAbove) / 2.0, size.z / 2 + 0.5 };
		const double slack[3] = { 0.5 + hysteresis, (size.y - leastAbove - leastBelow) / 2.0, 0.5 + hysteresis };
		const int64_t min[3] = { box.min.x, box.min.y, box.min.z };

		bool isOutside = box.size.x == 0;

		for (int axis = 0; axis < 3; ++axis)
		{
			isOutside = isOutside || std::abs(inChunks[axis] - static_cast<double>(min[axis]) - places[axis]) > slack[axis];
		}

		if (isOutside == false)
		{
			return;
		}

		const auto lowest = [&](int in_axis)
		{
			return static_cast<int64_t>(std::floor(inChunks[in_axis] - places[in_axis] + 0.5));
		};

		box = { .min = { lowest(0), lowest(1), lowest(2) }, .size = { size.x, size.y, size.z } };

		if (inout_renderer.SetTerrainRegion(ToRenderer(box.min)) != Error::NONE)
		{
			SOLAR_LOG_ERR(WORLD, "Failed to move the terrain the renderer holds");
		}

		std::erase_if(waiting, [this](const ChunkCoord& in_chunk) { return box.Contains(in_chunk) == false; });
	}

	void TerrainView::Update(std::span<const ChunkCoord> in_arrived, int in_stillToCome, bool in_isFillingAll, const Terrain& in_terrain, Renderer& inout_renderer)
	{
		waiting.insert(waiting.end(), in_arrived.begin(), in_arrived.end());
		stillToCome = in_stillToCome;

		if (isFilling == false && (stillToCome > 0 || waiting.empty() == false))
		{
			isFilling = true;
			fillStart = std::chrono::steady_clock::now();
		}

		// Kept up until the last of them is drawn, as they go on waiting here after the last has arrived. So does
		// a backlog that built up any other way
		isFillingAll = isFillingAll || in_isFillingAll || static_cast<int64_t>(waiting.size()) * 4 >= box.size.x * box.size.y * box.size.z;

		Upload(in_terrain, inout_renderer);

		if (isFilling && stillToCome == 0 && waiting.empty())
		{
			isFilling = false;
			isFillingAll = false;
			lastFillMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - fillStart).count();

			SOLAR_LOG_INFO(WORLD, "Filled the terrain around chunk {} {} {} in {:.0f} ms", box.min.x + box.size.x / 2, box.min.y + box.size.y / 2, box.min.z + box.size.z / 2, lastFillMilliseconds);
		}
	}

	void TerrainView::Upload(const Terrain& in_terrain, Renderer& inout_renderer)
	{
		if (waiting.empty())
		{
			return;
		}

		// A chunk that is all air is not kept, and is sent as this so that whatever the renderer had in its slot goes
		static const std::array<BlockEntry, chunkBlockCount> air{};

		// How many fit is estimated from what they have been costing
		const double affordable = (isFillingAll ? fillAllBudgetMilliseconds : budgetMilliseconds) / std::max(uploadMilliseconds, 0.01);
		const size_t count = std::min(waiting.size(), static_cast<size_t>(std::max(affordable, 1.0)));

		std::vector<TerrainChunk> chunks;
		chunks.reserve(count);

		for (size_t index = 0; index < count; ++index)
		{
			const Chunk* const chunk = in_terrain.FindChunk(waiting[index]);
			chunks.push_back({ .coord = ToRenderer(waiting[index]), .blocks = chunk != nullptr ? chunk->blocks.data() : air.data() });
		}

		const auto start = std::chrono::steady_clock::now();

		if (inout_renderer.SetTerrainChunks(chunks.data(), static_cast<int>(chunks.size())) != Error::NONE)
		{
			SOLAR_LOG_ERR(WORLD, "Failed to hand {} terrain chunks to the renderer", chunks.size());
		}

		// Eased, since chunks of open air cost far less than ones holding the ground
		const std::chrono::duration<double, std::milli> spent = std::chrono::steady_clock::now() - start;
		uploadMilliseconds += (spent.count() / static_cast<double>(count) - uploadMilliseconds) * 0.25;

		waiting.erase(waiting.begin(), waiting.begin() + static_cast<std::ptrdiff_t>(count));
	}

	TerrainView::Status TerrainView::GetStatus() const
	{
		return {
			.box = box,
			.pending = stillToCome + static_cast<int>(waiting.size()),
			.focus = focus,

			// The focus can be up to the hysteresis past the far side of the middle chunk before the box
			// follows, so that much less than half the box
			.loadedRadius = (static_cast<double>(std::min(box.size.x, box.size.z) / 2) - 1.0 - hysteresis) * chunkMetres,
			.lastFillMilliseconds = lastFillMilliseconds,
		};
	}
}
