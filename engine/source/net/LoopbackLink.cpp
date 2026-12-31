#include "net/LoopbackLink.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace solar::net
{
	namespace
	{
		// With everything lost, an ordered packet would be sent again for ever
		constexpr double mostLoss = 0.9;
	}

	double LoopbackLink::Random()
	{
		return static_cast<double>(random() - std::minstd_rand::min()) / (static_cast<double>(std::minstd_rand::max() - std::minstd_rand::min()) + 1.0);
	}

	void LoopbackLink::End::Send(Lane in_lane, std::span<const uint8_t> in_bytes)
	{
		if (link.isClosed)
		{
			return;
		}

		const double ping = std::max(static_cast<double>(link.conditions.ping), 0.0) / 1000.0;
		const double unevenness = std::max(static_cast<double>(link.conditions.unevenness), 0.0) / 1000.0;
		const double loss = std::clamp(static_cast<double>(link.conditions.loss) / 100.0, 0.0, mostLoss);

		double arrival = link.now + ping / 2.0 + link.Random() * unevenness;

		while (link.Random() < loss)
		{
			if (in_lane == Lane::LOOSE)
			{
				return;
			}

			// It takes about there and back for the sender to notice
			arrival += ping + link.Random() * unevenness;
		}

		if (in_lane != Lane::LOOSE)
		{
			double& lastArrival = other->lastArrivals[static_cast<size_t>(in_lane)];
			arrival = std::max(arrival, lastArrival);
			lastArrival = arrival;
		}

		// After any arriving at the same moment, which keeps them in the order they were sent
		const auto place = std::upper_bound(other->arriving.begin(), other->arriving.end(), arrival, [](double in_arrival, const Packet& in_packet)
		{
			return in_arrival < in_packet.arrival;
		});

		other->arriving.insert(place, { .arrival = arrival, .bytes = { in_bytes.begin(), in_bytes.end() } });
	}

	bool LoopbackLink::End::Receive(std::vector<uint8_t>& out_bytes)
	{
		if (arriving.empty() || arriving.front().arrival > link.now)
		{
			return false;
		}

		out_bytes = std::move(arriving.front().bytes);
		arriving.pop_front();

		return true;
	}
}
