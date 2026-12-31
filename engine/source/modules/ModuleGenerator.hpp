#pragma once

#include "solar/core/Error.hpp"
#include "solar/world/Block.hpp"

#include <span>

namespace solar
{
	// One copy of a module that makes terrain. Copies share nothing they can change, so each can be used on a thread of its
	// own, but only by one at a time. None may outlive the ModuleRuntime it came from
	class ModuleGenerator
	{
	public:
		virtual ~ModuleGenerator() = default;

		// Fills in one chunk, and leaves alone whatever the module says nothing about. out_blocks has to hold chunkBlockCount
		// entries. Fails if the module stops while it is at it, or any copy of the same build has before
		[[nodiscard]] virtual Error Generate(const world::ChunkCoord& in_coord, std::span<world::BlockEntry> out_blocks) = 0;
	};
}
