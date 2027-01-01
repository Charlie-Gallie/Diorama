#include "core/LogHistory.hpp"

#include "solar/text/Format.hpp"

#include <spdlog/details/os.h>

#include <algorithm>
#include <ctime>
#include <string_view>
#include <utility>

namespace solar::log
{
	namespace
	{
		Level ToLevel(spdlog::level::level_enum in_level)
		{
			switch (in_level)
			{
			case spdlog::level::trace:
			case spdlog::level::debug:
				return Level::TRACE;

			case spdlog::level::warn:
				return Level::WARN;

			case spdlog::level::err:
				return Level::ERR;

			case spdlog::level::critical:
				return Level::FATAL;

			default:
				return Level::INFO;
			}
		}

		Category ToCategory(std::string_view in_name)
		{
			for (int index = 0; index < static_cast<int>(Category::COUNT_); ++index)
			{
				if (GetName(static_cast<Category>(index)) == in_name)
				{
					return static_cast<Category>(index);
				}
			}

			return Category::CORE;
		}

		std::string DescribeTime(spdlog::log_clock::time_point in_time)
		{
			const std::tm time = spdlog::details::os::localtime(spdlog::log_clock::to_time_t(in_time));

			return text::Format(
				"{}{}:{}{}:{}{}",
				time.tm_hour / 10, time.tm_hour % 10, time.tm_min / 10, time.tm_min % 10, time.tm_sec / 10, time.tm_sec % 10
			);
		}

		std::string DescribePlace(const spdlog::source_loc& in_source)
		{
			if (in_source.empty() || in_source.filename == nullptr)
			{
				return {};
			}

			const std::string_view path = in_source.filename;
			const size_t separator = path.find_last_of("\\/");

			return text::Format("{}:{}", separator == std::string_view::npos ? path : path.substr(separator + 1), in_source.line);
		}

		// Never in the middle of a character, which in UTF-8 goes on for as long as bytes start with 10
		std::string_view CutTo(std::string_view in_text, size_t in_bytes)
		{
			if (in_text.size() <= in_bytes)
			{
				return in_text;
			}

			while (in_bytes > 0 && (static_cast<unsigned char>(in_text[in_bytes]) & 0xC0) == 0x80)
			{
				--in_bytes;
			}

			return in_text.substr(0, in_bytes);
		}
	}

	void LogHistory::ReadSince(uint64_t& inout_number, std::vector<Message>& out_messages)
	{
		const std::lock_guard lock(mutex_);

		out_messages.clear();

		const size_t missed = static_cast<size_t>(std::min<uint64_t>(count - std::min(inout_number, count), messages.size()));
		out_messages.assign(messages.end() - static_cast<std::ptrdiff_t>(missed), messages.end());
		inout_number = count;
	}

	void LogHistory::sink_it_(const spdlog::details::log_msg& in_message)
	{
		const std::string_view text(in_message.payload.data(), in_message.payload.size());

		messages.push_back({
			.category = ToCategory({ in_message.logger_name.data(), in_message.logger_name.size() }),
			.level = ToLevel(in_message.level),
			.time = DescribeTime(in_message.time),
			.text = std::string(CutTo(text, maxTextBytes)),
			.place = DescribePlace(in_message.source),
		});

		if (messages.size() > maxMessages)
		{
			messages.pop_front();
		}

		++count;
	}
}
