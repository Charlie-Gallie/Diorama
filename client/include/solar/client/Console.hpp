#pragma once

#include "solar/core/Log.hpp"
#include "solar/core/LogMessages.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string_view>
#include <vector>

namespace solar
{
	// Which lines are shown, kept between runs
	struct ConsoleSettings
	{
		// Load times, sizes and the like, which otherwise only go to the log file
		bool showDetails = false;

		bool showCore = true;
		bool showPlatform = true;
		bool showRender = true;
		bool showModules = true;
		bool showWorld = true;
		bool showNetwork = true;

		bool* GetShown(log::Category in_category);

		bool operator==(const ConsoleSettings&) const = default;
	};

	// What the console window shows, and nothing about how it is drawn
	class Console
	{
	public:
		struct Line
		{
			// Counts up by one for each line there has been
			uint64_t number = 0;

			log::Message message;
		};

		// Takes in whatever has been logged since the last time. Once a frame
		void Update();

		void Clear() { lines.clear(); }

		// Oldest first
		const std::deque<Line>& GetLines() const { return lines; }

		// Whether a line is shown. The search matches upper and lower case alike, and an empty one matches everything
		static bool IsShown(const Line& in_line, ConsoleSettings in_settings, std::string_view in_search);

		bool isOpen = false;

	private:
		static constexpr size_t maxLines = 4000;

		std::deque<Line> lines;
		uint64_t nextNumber = 0;

		// How far through the log it is
		uint64_t readNumber = 0;

		// Kept between frames so that each is not an allocation of its own
		std::vector<log::Message> newMessages;
	};
}
