#pragma once

#include "solar/world/Block.hpp"

#include <string_view>
#include <vector>

namespace solar
{
	class ModuleRuntime;
}

namespace solar::world
{
	class Terrain;

	// A box of whole chunks
	struct ChunkBox
	{
		ChunkCoord min;
		ChunkCoord size;

		bool Contains(const ChunkCoord& in_chunk) const
		{
			return in_chunk.x >= min.x && in_chunk.x < min.x + size.x &&
				in_chunk.y >= min.y && in_chunk.y < min.y + size.y &&
				in_chunk.z >= min.z && in_chunk.z < min.z + size.z;
		}

		bool operator==(const ChunkBox&) const = default;
	};

	// The server's half of streaming terrain: has the generator make whatever chunks are wanted, nearest
	// first, a few at a time so that nothing waits for it. It knows nothing of drawing, which is up to
	// whoever asked for them.
	//
	// There is one box while there is one player
	class ChunkLoader
	{
	public:
		// The chunks that are wanted, and the one to load around. What is in the box already stays, and what
		// has left it is dropped, to be made again from the seed if it comes back
		void SetWanted(const ChunkBox& in_box, const ChunkCoord& in_centre, Terrain& inout_terrain);

		// Makes every chunk in the box again, as when the generator has been rebuilt. Each is there as it was
		// until it is replaced
		void ReloadAll();

		// Makes chunks until this call's share of time is spent, and always at least one, so the box keeps
		// filling however slow a chunk is. in_generator is the module that answers OnGenerateChunk
		void Load(std::string_view in_generator, ModuleRuntime& inout_modules, Terrain& inout_terrain);

		// What has been loaded since this was last asked, in that order
		std::vector<ChunkCoord> TakeLoaded();

		int GetPendingCount() const { return static_cast<int>(pending.size()); }

		// Whether most of the box is missing, so filling it matters more than a steady frame rate
		bool IsFillingAll() const { return isFillingAll; }

	private:
		// Empty until something is wanted
		ChunkBox box;
		ChunkCoord centre;

		// Chunks still to make, furthest first so the nearest is taken off the back
		std::vector<ChunkCoord> pending;
		bool needsSort = false;
		bool isFillingAll = false;

		std::vector<ChunkCoord> loaded;
	};
}
