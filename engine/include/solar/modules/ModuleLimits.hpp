#pragma once

// How much of the machine one module may use. Generous, as they are there to stop a module that has gone wrong from taking
// the game down with it, and nothing sensible comes near them. A native module has none

#include <cstdint>

namespace solar::modules
{
	// How much memory it may have. A module that makes terrain runs as up to four copies, and this much is for each of those
	inline constexpr uint64_t mostMemory = 256ull * 1024 * 1024;
	inline constexpr uint64_t mostGeneratorMemory = 64ull * 1024 * 1024;

	// How long one call into it may take
	inline constexpr uint64_t mostCallMilliseconds = 1000;

	// How far its OnTick may fall behind, if it takes longer than a tick lasts. A slow tick now and then is caught up on and
	// does no harm, but a module that never catches up would slow the whole game down for good
	inline constexpr uint64_t mostBehindMilliseconds = 1000;
}
