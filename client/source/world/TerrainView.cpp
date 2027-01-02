#include "world/TerrainView.hpp"

#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace solar::world
{
namespace
{
// How long a frame may spend handing chunks to the renderer. A frame always does at least one, so the
// box keeps filling however slow a chunk is
constexpr double budgetMilliseconds = 2.8;

// The same while most of the box is missing, at startup or after the generator changed. Finishing
// sooner matters more than a steady frame rate then
constexpr double fillAllBudgetMilliseconds = 11.0;

// HasRoomFor has made sure that they fit
IVec3 ToRenderer(const ChunkCoord& in_chunk)
{
	return { static_cast<int>(in_chunk.x), static_cast<int>(in_chunk.y), static_cast<int>(in_chunk.z) };
}

// The renderer counts blocks in 32 bits, and this leaves room around the edge
constexpr int64_t furthestChunk = int64_t{ 1 } << 25;

// Whether anything has aged on the side of a chunk, or the edge or corner, that in_from is the way to.
bool HasAgedAt(const Chunk& in_chunk, const IVec3& in_from, const Renderer& in_renderer)
{
	const auto first = [](int in_way)
	{
		return in_way > 0 ? chunkBlocks - 1 : 0;
	};
	const auto last = [](int in_way)
	{
		return in_way < 0 ? 0 : chunkBlocks - 1;
	};

	for (int z = first(in_from.z); z <= last(in_from.z); ++z)
	{
		for (int y = first(in_from.y); y <= last(in_from.y); ++y)
		{
			for (int x = first(in_from.x); x <= last(in_from.x); ++x)
			{
				const BlockType type = BlockTypeOf(in_chunk.blocks[static_cast<size_t>(ChunkBlockIndex(x, y, z))]);
				const BlockLook* const look = type == airBlock ? nullptr : in_renderer.FindBlockLook(type);

				if (look != nullptr && look->aged > 0.0f)
				{
					return true;
				}
			}
		}
	}

	return false;
}

// Calls in_function(offset, coord) for the chunks around one.
template <typename Function>
void ForEachAround(const ChunkCoord& in_chunk, Function&& in_function)
{
	for (int index = 0; index < 27; ++index)
	{
		const IVec3 offset(index % 3 - 1, index / 3 % 3 - 1, index / 9 - 1);

		if (offset != IVec3(0))
		{
			in_function(offset, ChunkCoord{ in_chunk.x + offset.x, in_chunk.y + offset.y, in_chunk.z + offset.z });
		}
	}
}
}

bool TerrainView::HasRoomFor(const ChunkBox& in_box)
{
	const IVec3 size = Renderer::GetTerrainRegionSize();

	const auto fits = [](int64_t in_min, int64_t in_size, int in_most)
	{
		return in_size > 0 && in_size <= in_most && in_min >= -furthestChunk && in_min <= furthestChunk;
	};

	return fits(in_box.min.x, in_box.size.x, size.x) && fits(in_box.min.y, in_box.size.y, size.y) && fits(in_box.min.z, in_box.size.z, size.z);
}

void TerrainView::SetBox(const ChunkBox& in_box, Renderer& inout_renderer)
{
	SOLAR_ASSERT(HasRoomFor(in_box), "There is no room for {} chunks of terrain", in_box.GetCount());

	box = in_box;

	if (inout_renderer.SetTerrainRegion(ToRenderer(box.min)) != Error::NONE)
	{
		SOLAR_LOG_ERR(WORLD, "Failed to move the terrain the renderer holds");
	}

	std::erase_if(waiting, [this](const ChunkCoord& in_chunk)
	{
		return box.Contains(in_chunk) == false;
	});
}

void TerrainView::Add(const ChunkCoord& in_chunk, const Terrain& in_terrain, const Renderer& in_renderer)
{
	waiting.push_back(in_chunk);

	// Nothing fades towards air.
	if (in_terrain.FindChunk(in_chunk) == nullptr)
	{
		return;
	}

	ForEachAround(in_chunk, [&](const IVec3& in_offset, const ChunkCoord& in_neighbor)
	{
		const Chunk* const neighbor = in_terrain.FindChunk(in_neighbor);

		if (neighbor != nullptr && HasAgedAt(*neighbor, -in_offset, in_renderer) &&
			std::find(waiting.begin(), waiting.end(), in_neighbor) == waiting.end())
		{
			waiting.push_back(in_neighbor);
		}
	});
}

void TerrainView::AddAll(const Terrain& in_terrain)
{
	const ChunkCoord middle = ChunkOf(focus);

	const auto distanceTo = [&middle](const ChunkCoord& in_chunk)
	{
		const int64_t x = std::abs(in_chunk.x - middle.x);
		const int64_t y = std::abs(in_chunk.y - middle.y);
		const int64_t z = std::abs(in_chunk.z - middle.z);

		return std::max({ x, y, z });
	};

	// Air is what the renderer has where it has forgotten a chunk, so the ones that are not kept can be left out.
	waiting.clear();

	in_terrain.ForEachChunk([this](const ChunkCoord& in_chunk, const Chunk&)
	{
		waiting.push_back(in_chunk);
	});

	std::sort(waiting.begin(), waiting.end(), [&distanceTo](const ChunkCoord& in_left, const ChunkCoord& in_right)
	{
		return distanceTo(in_left) < distanceTo(in_right);
	});
}

void TerrainView::Update(const Terrain& in_terrain, Renderer& inout_renderer)
{
	if (isFilling == false && (stillToCome > 0 || waiting.empty() == false))
	{
		isFilling = true;
		fillStart = std::chrono::steady_clock::now();
	}

	// Kept up until the last of them is drawn, as they go on waiting here after the last has arrived
	isFillingAll = isFillingAll ||
		static_cast<int64_t>(stillToCome) * 4 >= box.GetCount() ||
		static_cast<int64_t>(waiting.size()) * 8 >= box.GetCount();

	Upload(in_terrain, inout_renderer);

	if (isFilling && stillToCome == 0 && waiting.empty())
	{
		isFilling = false;
		isFillingAll = false;
		lastFillMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - fillStart).count();

		SOLAR_LOG_TRACE(WORLD, "Filled the terrain around chunk {} {} {} in {:.0f} ms", box.min.x + box.size.x / 2, box.min.y + box.size.y / 2, box.min.z + box.size.z / 2, lastFillMilliseconds);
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
		TerrainChunk& added = chunks.emplace_back();
		added.coord = ToRenderer(waiting[index]);
		added.blocks = chunk != nullptr ? chunk->blocks.data() : air.data();

		ForEachAround(waiting[index], [&](const IVec3& in_offset, const ChunkCoord& in_neighbor)
		{
			const Chunk* const neighbor = in_terrain.FindChunk(in_neighbor);
			added.around[ChunkAround(in_offset)] = neighbor != nullptr ? neighbor->blocks.data() : nullptr;
		});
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
		.pending = static_cast<int>(stillToCome) + static_cast<int>(waiting.size()),
		.focus = focus,

		// The focus can be up to boxHysteresis past the far side of the middle chunk before the box
		// follows, so that much less than half the box
		.loadedRadius = (static_cast<double>(std::min(box.size.x, box.size.z) / 2) - 1.0 - boxHysteresis) * chunkMetres,
		.loadedDepth = GetLeastDepth(box.size.y),
		.isAroundFocus = FollowWithBox(box, box.size, focus) == box,
		.lastFillMilliseconds = lastFillMilliseconds,
	};
}
}
