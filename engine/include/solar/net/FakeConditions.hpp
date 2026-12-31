#pragma once

namespace solar::net
{
	// A worse network than there really is, to find out how the game copes with one. All zero is a perfect network
	struct FakeConditions
	{
		// How long there and back takes, in milliseconds
		float ping = 0.0f;

		// Up to this much more each way, different for every packet, in milliseconds
		float unevenness = 0.0f;

		// How many packets out of a hundred never arrive
		float loss = 0.0f;
	};
}
