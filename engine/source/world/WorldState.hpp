#pragma once

#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

#include <cstdint>

namespace solar::world
{
	// What there is until worlds can be created and saved, unless --seed says otherwise
	inline constexpr uint64_t defaultSeed = 20261220;

	// Everything there is in one world. A plain object rather than anything global, so that a server and a
	// client in one process each have their own, and a server can hold several
	struct WorldState
	{
		// The block types have to outlive this
		explicit WorldState(const BlockTypes& in_blockTypes) :
			terrain(in_blockTypes)
		{
		}

		Terrain terrain;
		EntityStore entities;

		// What the terrain is generated from
		uint64_t seed = 0;

		// How many ticks it has been through
		uint64_t tick = 0;
	};
}
