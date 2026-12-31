#pragma once

#include "solar/core/Math.hpp"

namespace solar::player
{
	// A key that walks, as it is this tick. Presses are counted, as there can be several in a tick and none of them held by the
	// end of it
	struct WalkKey
	{
		int presses = 0;
		bool isHeld = false;

		bool IsDown() const { return isHeld || presses > 0; }
	};

	struct WalkKeys
	{
		WalkKey forward;
		WalkKey back;
		WalkKey right;
		WalkKey left;
	};

	// Which way they ask for, right and forward, from -1 to 1 each. Of two opposite keys it is the one pressed last, so rolling
	// a finger from one to the other never stops in between
	IVec2 ChooseWay(const WalkKeys& in_keys, const IVec2& in_before);
}
