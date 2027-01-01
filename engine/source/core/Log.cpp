#include "solar/core/Log.hpp"

#include "core/LogFile.hpp"
#include "core/LogHistory.hpp"
#include "core/LogMute.hpp"
#include "solar/core/LogMessages.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <array>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace solar::log
{
	namespace
	{
		constexpr size_t categoryCount = static_cast<size_t>(Category::COUNT_);

		// One logger per category but all using the same sink
		// This means we get an interleaved output in the right order
		std::array<std::shared_ptr<spdlog::logger>, categoryCount> loggers;

		// For showing in the game
		std::shared_ptr<LogHistory> history;

		// How many MuteScopes there are on this thread
		thread_local int muteCount = 0;

		constexpr spdlog::level::level_enum ToSpdlogLevel(Level in_level)
		{
			switch (in_level)
			{
			case Level::TRACE:
				return spdlog::level::trace;

			case Level::INFO:
				return spdlog::level::info;

			case Level::WARN:
				return spdlog::level::warn;

			case Level::ERR:
				return spdlog::level::err;

			case Level::FATAL:
				return spdlog::level::critical;

			case Level::COUNT_:
				break;
			}

			return spdlog::level::info;
		}
	}

	MuteScope::MuteScope()
	{
		++muteCount;
	}

	MuteScope::~MuteScope()
	{
		--muteCount;
	}

	std::string_view GetName(Category in_category)
	{
		switch (in_category)
		{
		case Category::CORE:
			return "CORE";

		case Category::PLATFORM:
			return "PLATFORM";

		case Category::RENDER:
			return "RENDER";

		case Category::MODULES:
			return "MODULES";

		case Category::WORLD:
			return "WORLD";

		case Category::NETWORK:
			return "NETWORK";

		case Category::COMMANDS:
			return "COMMANDS";

		default:
			return "UNKNOWN";
		}
	}

	void Initialize(std::string_view in_fileName)
	{
		auto consoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();

		// %n is the logger name, which equates to the log::Category
		// %^ and %$ bracket the region the console sink colours
		// %s is the source file basename and %# its line - only emitted when
		// Location is populated, which it is not in Shipping
		constexpr const char* consolePattern = "%^[%T.%e] %n [%l]%$: %v";
#if SOLAR_LOG_LOCATION_ENABLED
		constexpr const char* filePattern = "[%Y-%m-%d %T.%e] %n [%l] %s:%#: %v";
#else
		constexpr const char* filePattern = "[%Y-%m-%d %T.%e] %n [%l]: %v";
#endif

		consoleSink->set_pattern(consolePattern);
		consoleSink->set_level(spdlog::level::info);

		history = std::make_shared<LogHistory>();

		std::vector<spdlog::sink_ptr> sinks = { consoleSink, history };

		const auto logFile = std::make_shared<LogFile>();
		const bool hasFile = in_fileName.empty() == false && logFile->Open(in_fileName);

		if (hasFile)
		{
			logFile->set_pattern(filePattern);
			sinks.push_back(logFile);
		}

		for (size_t index = 0; index < categoryCount; ++index)
		{
			auto logger = std::make_shared<spdlog::logger>(
				std::string(GetName(static_cast<Category>(index))),
				sinks.begin(),
				sinks.end()
			);

			logger->set_level(spdlog::level::trace);

			// Whatever came just before a crash is what explains it, so nothing waits to be written
			logger->flush_on(spdlog::level::trace);

			loggers[index] = std::move(logger);
		}

		if (in_fileName.empty() == false && hasFile == false)
		{
			SOLAR_LOG_WARN(CORE, "There is no log file, as nothing can be written beside the executable");
		}
	}

	void Shutdown()
	{
		// A log without this ended some other way
		SOLAR_LOG_INFO(CORE, "Closed");

		for (auto& logger : loggers)
		{
			if (logger != nullptr)
			{
				logger->flush();
			}

			logger.reset();
		}

		history.reset();

		spdlog::shutdown();
	}

	void ReadSince(uint64_t& inout_number, std::vector<Message>& out_messages)
	{
		out_messages.clear();

		if (history != nullptr)
		{
			history->ReadSince(inout_number, out_messages);
		}
	}

	void SetLevel(Category in_category, Level in_level)
	{
		auto& logger = loggers[static_cast<size_t>(in_category)];

		if (logger != nullptr)
		{
			logger->set_level(ToSpdlogLevel(in_level));
		}
	}

	void Write(Category in_category, Level in_level, const Location& in_location, std::string_view in_text)
	{
		auto& logger = loggers[static_cast<size_t>(in_category)];

		if (logger == nullptr || muteCount > 0)
		{
			return; // Logged before Initialize, after Shutdown or while muted.
		}

		// Everything that is given this is finished with it by the time the call returns
		const std::string file(in_location.file);
		const spdlog::source_loc sourceLocation{
			file.c_str(),
			in_location.line,
			""
		};

		logger->log(sourceLocation, ToSpdlogLevel(in_level), in_text);
	}
}
