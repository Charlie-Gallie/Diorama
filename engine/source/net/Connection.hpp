#pragma once

#include <cstdint>
#include <span>
#include <vector>

namespace solar::net
{
	// How much a message matters
	enum class Lane
	{
		// Arrives, and in the order sent. One that is lost holds up the ones after it until it has been sent again
		ORDERED,

		// The same, for whatever is large and can wait, so that it never holds up what cannot. Nothing in one of the two
		// says when anything in the other arrives
		TERRAIN,

		// Sent once. May never arrive, or arrive after something sent later
		LOOSE,

		COUNT_
	};

	// One end of a line between a client and a server. What is sent at one end arrives at the other in whole
	// messages, and neither end can tell what is in between
	class Connection
	{
	public:
		virtual ~Connection() = default;

		virtual void Send(Lane in_lane, std::span<const uint8_t> in_bytes) = 0;

		// The next message that has arrived. False once there are no more for now
		[[nodiscard]] virtual bool Receive(std::vector<uint8_t>& out_bytes) = 0;

		// Ends it for both. What was already sent still arrives
		virtual void Close() = 0;

		// Stays true after the other end closes it until everything sent before that has been received
		virtual bool IsOpen() const = 0;

		// Whether the other end is in this very program, which nobody joining from elsewhere can ever be
		virtual bool IsInProcess() const { return false; }
	};
}
