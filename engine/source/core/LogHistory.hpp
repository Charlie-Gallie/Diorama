#pragma once

#include "solar/core/LogMessages.hpp"

#include <spdlog/sinks/base_sink.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace solar::log
{
	// The latest messages, kept for showing in the game. Each is a copy, as what a module logs is in memory of its own that
	// is gone once it reloads
	class LogHistory : public spdlog::sinks::base_sink<std::mutex>
	{
	public:
		// As log::ReadSince
		void ReadSince(uint64_t& inout_number, std::vector<Message>& out_messages);

	protected:
		void sink_it_(const spdlog::details::log_msg& in_message) override;
		void flush_() override {}

	private:
		static constexpr size_t maxMessages = 4000;

		// Longer ones, such as the output of a failed build, are cut off here. The log file has all of it
		static constexpr size_t maxTextBytes = 8 * 1024;

		std::deque<Message> messages;

		// How many there have been
		uint64_t count = 0;
	};
}
