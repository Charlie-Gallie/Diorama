#pragma once

#include "solar/modules/ModuleLimits.hpp"
#include "solar/world/World.hpp"

#include <algorithm>

namespace solar
{
	// How long something takes each tick, and how far behind that has put the game
	class TickTimer
	{
	public:
		void Add(double in_milliseconds)
		{
			// Over about the last third of a second, so that it can be read. Until there has been that much, over what there is
			ticks = std::min(ticks + 1, mostAveraged);
			average += (in_milliseconds - average) / ticks;

			// No single tick counts for much. The machine may have gone to sleep in the middle of it
			behind = std::max(0.0, behind + std::min(in_milliseconds, mostCounted) - tickMilliseconds);
		}

		double GetAverage() const { return average; }
		bool IsKeepingUp() const { return behind == 0.0; }
		bool IsTooFarBehind() const { return behind > static_cast<double>(modules::mostBehindMilliseconds); }

		static constexpr double tickMilliseconds = world::tickSeconds * 1000.0;

	private:
		static constexpr double mostCounted = 250.0;

		static constexpr int mostAveraged = 20;

		int ticks = 0;
		double average = 0.0;
		double behind = 0.0;
	};
}
