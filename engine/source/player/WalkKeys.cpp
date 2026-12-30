#include "player/WalkKeys.hpp"

namespace solar::player
{
	namespace
	{
		int Choose(const WalkKey& in_plus, const WalkKey& in_minus, int in_before)
		{
			if (in_plus.IsDown() && in_minus.IsDown())
			{
				// Both pressed within a tick, so the one that is still held
				if (in_plus.presses > 0 && in_minus.presses > 0)
				{
					return in_minus.isHeld && in_plus.isHeld == false ? -1 : 1;
				}

				return in_plus.presses > 0 || (in_minus.presses == 0 && in_before > 0) ? 1 : -1;
			}

			return in_plus.IsDown() ? 1 : (in_minus.IsDown() ? -1 : 0);
		}
	}

	IVec2 ChooseWay(const WalkKeys& in_keys, const IVec2& in_before)
	{
		return { Choose(in_keys.right, in_keys.left, in_before.x), Choose(in_keys.forward, in_keys.back, in_before.y) };
	}
}
