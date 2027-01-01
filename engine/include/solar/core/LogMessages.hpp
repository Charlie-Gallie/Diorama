#pragma once

#include "solar/core/Log.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Reading the log back. Apart from Log.hpp, which everything includes and every module compiles
namespace solar::log
{
	// One that was logged, for showing to somebody
	struct Message
	{
		Category category = Category::CORE;
		Level level = Level::INFO;

		// The local time, as 04:02:13
		std::string time;

		std::string text;

		// The file and line it came from, such as Renderer.cpp:42, or empty if that is not known
		std::string place;
	};

	// Replaces what is in out_messages with everything logged since the last call given the same inout_number, which starts
	// at 0. Only the latest few thousand are kept, so the oldest are missing if there have been more. From any thread
	void ReadSince(uint64_t& inout_number, std::vector<Message>& out_messages);
}
