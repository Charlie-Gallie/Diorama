#pragma once

#include "solar/core/Error.hpp"

namespace solar::world
{
class BlockTypes;
}

namespace solar
{
class Renderer;

// Reads the files of every kind of block and hands their drawings to the renderer.
// Nothing changes if any of them is wrong.
//
// out_wasTerrainForgotten is whether the renderer needs every chunk again.
[[nodiscard]] Error LoadBlockPatterns(
	const world::BlockTypes& in_blockTypes,
	Renderer& inout_renderer,
	bool& out_wasTerrainForgotten
);
}
