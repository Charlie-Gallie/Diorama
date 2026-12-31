#pragma once

#include "modules/ModuleGenerator.hpp"
#include "solar/world/Block.hpp"

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace solar::world
{
	struct MadeChunk
	{
		ChunkCoord coord;
		std::unique_ptr<std::array<BlockEntry, chunkBlockCount>> blocks;

		// The same as PackChunk makes it, ready to send
		std::vector<uint8_t> packed;
	};

	// Makes chunks on threads of its own, one for each copy of the generator, and never touches the world. What is asked for
	// comes back in whatever order it is finished
	class ChunkGenerator
	{
	public:
		// Makes chunks with these from now on, and forgets whatever was asked of the ones before. Waits for those to finish
		// the chunk they are on
		void SetGenerators(std::vector<std::unique_ptr<ModuleGenerator>> in_generators);

		// How many more jobs it is worth asking for. Only a few wait at a time, so that what is wanted can still change
		size_t GetRoom() const;

		// Asks for some chunks, which one thread makes in this order. Those of one column belong together, as most generators
		// work out something for a whole column and can then use it for every chunk in it
		void Make(std::vector<ChunkCoord> in_chunks);

		// Everything that has been finished since the last call. A generator that stops leaves out the chunk it was on and
		// all that come after
		std::vector<MadeChunk> Take();

		// Forgets everything that has been asked for, so none of it comes back
		void Cancel();

	private:
		struct Job
		{
			std::vector<ChunkCoord> chunks;

			// The round it was asked for in
			uint64_t round = 0;
		};

		void Run(std::stop_token in_stop, ModuleGenerator& in_generator);

		mutable std::mutex mutex;
		std::condition_variable_any hasJobs;

		// All of these are used by every thread, with the mutex held
		std::deque<Job> jobs;
		std::vector<MadeChunk> made;

		// Goes up when everything is forgotten, so that what was still being made then can be told apart
		uint64_t round = 0;

		// How many jobs are being worked on
		size_t underway = 0;

		std::vector<std::unique_ptr<ModuleGenerator>> generators;

		// Declared last, so they have stopped before anything they use goes
		std::vector<std::jthread> threads;
	};
}
