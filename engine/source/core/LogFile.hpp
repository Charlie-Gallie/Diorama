#pragma once

#include <spdlog/sinks/base_sink.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string_view>

namespace solar::log
{
	// Everything logged, in a file of its own for each run. Only the newest few are kept
	class LogFile : public spdlog::sinks::base_sink<std::mutex>
	{
	public:
		// The files are in a logs folder beside the executable, called in_name and when they were started.
		// Returns false if there is nowhere to write
		[[nodiscard]] bool Open(std::string_view in_name);

	protected:
		void sink_it_(const spdlog::details::log_msg& in_message) override;
		void flush_() override;

	private:
		// Keeps what there is under another name and carries on in an empty file
		void StartAgain();

		std::filesystem::path path;
		std::ofstream file;
		size_t size = 0;
	};
}
