#pragma once

#include "solar/core/Log.hpp"

namespace solar
{
	// Logging for as long as it exists, so that returning early cannot skip Shutdown
	struct LogScope
	{
		LogScope() { log::Initialize(); }
		~LogScope() { log::Shutdown(); }

		LogScope(const LogScope&) = delete;
		LogScope& operator=(const LogScope&) = delete;
	};
}
