#include "world/ChunkGenerator.hpp"

#include "world/ChunkPacking.hpp"

#include <SDL3/SDL_thread.h>

#include <algorithm>
#include <utility>

namespace solar::world
{
	namespace
	{
		// One being made and one to go on with, so that no thread runs out between two frames
		constexpr size_t jobsPerThread = 2;
	}

	void ChunkGenerator::SetGenerators(std::vector<std::unique_ptr<ModuleGenerator>> in_generators)
	{
		// All are told to stop before any is waited for
		for (std::jthread& thread : threads)
		{
			thread.request_stop();
		}

		threads.clear();
		Cancel();

		generators = std::move(in_generators);

		for (const std::unique_ptr<ModuleGenerator>& generator : generators)
		{
			threads.emplace_back([this, &generator = *generator](std::stop_token in_stop) { Run(std::move(in_stop), generator); });
		}
	}

	size_t ChunkGenerator::GetRoom() const
	{
		const std::lock_guard lock(mutex);
		const size_t most = threads.size() * jobsPerThread;

		return most - std::min(most, jobs.size() + underway);
	}

	void ChunkGenerator::Make(std::vector<ChunkCoord> in_chunks)
	{
		{
			const std::lock_guard lock(mutex);
			jobs.push_back({ .chunks = std::move(in_chunks), .round = round });
		}

		hasJobs.notify_one();
	}

	std::vector<MadeChunk> ChunkGenerator::Take()
	{
		const std::lock_guard lock(mutex);
		return std::exchange(made, {});
	}

	void ChunkGenerator::Cancel()
	{
		const std::lock_guard lock(mutex);

		++round;
		jobs.clear();
		made.clear();
	}

	void ChunkGenerator::Run(std::stop_token in_stop, ModuleGenerator& in_generator)
	{
		// Drawing and the simulation come first
		SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);

		std::unique_lock lock(mutex);

		while (hasJobs.wait(lock, in_stop, [this] { return jobs.empty() == false; }) && in_stop.stop_requested() == false)
		{
			const Job job = std::move(jobs.front());
			jobs.pop_front();
			++underway;

			for (const ChunkCoord& chunk : job.chunks)
			{
				if (in_stop.stop_requested() || job.round != round)
				{
					break;
				}

				lock.unlock();

				// Whatever the generator says nothing about is air
				MadeChunk result{ .coord = chunk, .blocks = std::make_unique<std::array<BlockEntry, chunkBlockCount>>() };
				const bool isMade = in_generator.Generate(chunk, *result.blocks) == Error::NONE;

				if (isMade)
				{
					PackChunk(*result.blocks, result.packed);
				}

				lock.lock();

				if (isMade == false)
				{
					break;
				}

				if (job.round == round)
				{
					made.push_back(std::move(result));
				}
			}

			--underway;
		}
	}
}
