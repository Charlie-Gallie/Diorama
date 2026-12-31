#pragma once

#include "solar/world/Block.hpp"
#include "world/ChunkBox.hpp"

#include <cstddef>
#include <deque>
#include <string_view>
#include <vector>

namespace solar
{
	class ModuleRuntime;
}

namespace solar::world
{
	class Terrain;

	// The server's half of streaming terrain: has the generator make whatever chunks are wanted, a column
	// at a time with the nearest first, and a few at once so that nothing waits for it. It knows nothing of
	// drawing, which is up to whoever asked for them, and has to be handed each one that is made.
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

		const ChunkBox& GetBox() const { return box; }

		// The next of the chunks that have been loaded but not handed on yet, at most in_most of them
		std::vector<ChunkCoord> TakeLoaded(size_t in_most);

		// Has every chunk there already is handed on again, in the same order, for somebody who has none of them
		void HandOnAll(const Terrain& in_terrain);

		// How many chunks are still to be handed on, whether or not they have been made
		size_t GetWaitingCount() const { return pending.size() + loaded.size(); }

	private:
		// Empty until something is wanted
		ChunkBox box;
		ChunkCoord centre;

		// Chunks still to make, last to first so the next is taken off the back
		std::vector<ChunkCoord> pending;
		bool needsSort = false;

		// Whether most of the box is missing, so filling it matters more than a steady frame rate
		bool isFillingAll = false;

		// Made but not handed on yet, in the order they will be. Each is in here once at most
		std::deque<ChunkCoord> loaded;
	};
}
