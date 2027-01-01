#pragma once

#include "net/Connection.hpp"
#include "solar/net/FakeConditions.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <span>
#include <vector>

namespace solar::net
{
	// Joins a client and a server in the same process. A message can be received the moment it is sent, unless the
	// conditions say otherwise.
	//
	// Both ends have to be used from one thread, and must not outlive this
	class LoopbackLink
	{
	public:
		LoopbackLink()
		{
			clientEnd.other = &serverEnd;
			serverEnd.other = &clientEnd;
		}

		LoopbackLink(const LoopbackLink&) = delete;
		LoopbackLink& operator=(const LoopbackLink&) = delete;

		Connection& GetClientEnd() { return clientEnd; }
		Connection& GetServerEnd() { return serverEnd; }

		// Can be changed at any time, for what is sent from then on
		FakeConditions& GetConditions() { return conditions; }

		// Moves its clock on. It has one of its own so that a script plays the same every time
		void Advance(double in_seconds) { now += in_seconds; }

	private:
		struct Packet
		{
			double arrival = 0.0;
			std::vector<uint8_t> bytes;
		};

		class End final : public Connection
		{
		public:
			explicit End(LoopbackLink& in_link)
				: link(in_link) {}

			void Send(Lane in_lane, std::span<const uint8_t> in_bytes) override;
			[[nodiscard]] bool Receive(std::vector<uint8_t>& out_bytes) override;
			void Close() override { link.isClosed = true; }
			bool IsOpen() const override { return link.isClosed == false || arriving.empty() == false; }
			bool IsInProcess() const override { return true; }

			End* other = nullptr;

		private:
			LoopbackLink& link;

			// On the way to this end, soonest first
			std::deque<Packet> arriving;

			// When the last packet of each lane on its way here arrives, which the next cannot be before if it is one that
			// keeps its order
			std::array<double, static_cast<size_t>(Lane::COUNT_)> lastArrivals{};
		};

		// From 0 up to but not including 1
		double Random();

		End clientEnd{ *this };
		End serverEnd{ *this };

		FakeConditions conditions;
		double now = 0.0;
		bool isClosed = false;

		std::minstd_rand random;
	};
}
