#pragma once

#include "core/CrashLog.hpp"
#include "solar/core/Log.hpp"

#include <string_view>

namespace solar
{
	// Logging for as long as it exists, so that returning early cannot skip Shutdown
	struct LogScope
	{
		// The name is what the log files are called
		explicit LogScope(std::string_view in_name)
		{
			log::Initialize(in_name);
			log::LogCrashes();
		}

		~LogScope() { log::Shutdown(); }

		LogScope(const LogScope&) = delete;
		LogScope& operator=(const LogScope&) = delete;
	};
}
