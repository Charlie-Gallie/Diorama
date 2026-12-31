#pragma once

#include "solar/core/Error.hpp"

namespace solar::world
{
	class BlockTypes;
}

namespace solar
{
	class Renderer;

	// Reads every pattern of every kind of block and hands them to the renderer
	[[nodiscard]] Error LoadBlockPatterns(const world::BlockTypes& in_blockTypes, Renderer& inout_renderer);
}
