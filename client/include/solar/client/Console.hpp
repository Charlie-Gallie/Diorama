#pragma once

#include "solar/commands/CommandInfo.hpp"
#include "solar/commands/Commands.hpp"
#include "solar/core/Log.hpp"
#include "solar/core/LogMessages.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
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
		bool showCommands = true;

		bool* GetShown(log::Category in_category);

		bool operator==(const ConsoleSettings&) const = default;
	};

	// What the console window shows and what is typed into it, and nothing about how it is drawn
	class Console
	{
	public:
		enum class LineKind : uint8_t
		{
			LOG,

			// Something that was typed, and what was said about it
			TYPED,
			ANSWER,
			REFUSAL,
		};

		struct Line
		{
			// Counts up by one for each line there has been
			uint64_t number = 0;

			LineKind kind = LineKind::LOG;

			// Without a category or a place unless it is from the log
			log::Message message;
		};

		// Takes in whatever has been logged since the last time. Once a frame
		void Update();

		void Clear() { lines.clear(); }

		// Shows it and hands it on to whoever takes what was typed
		void Type(std::string_view in_text);
		std::vector<std::string> TakeTyped();

		void AddReply(commands::ReplyKind in_kind, std::string_view in_text);

		// Every command there is, for the two after this
		void SetCommands(std::vector<commands::CommandInfo> in_commands) { commands = std::move(in_commands); }

		// Finishes the name being typed as far as it can only be one thing, with a space after one that is whole. If there is
		// no more to add it shows what it could be
		void Complete(std::string& inout_text);

		// How to use the command being typed, or empty
		std::string GetHint(std::string_view in_text) const;

		// What was typed before, in place of in_current, which is given back once it has gone forward to the end again
		std::string GoBack(std::string_view in_current);
		std::string GoForward(std::string_view in_current);

		// Oldest first
		const std::deque<Line>& GetLines() const { return lines; }

		// Whether a line is shown. The search matches upper and lower case alike, and an empty one matches everything
		static bool IsShown(const Line& in_line, ConsoleSettings in_settings, std::string_view in_search);

		bool isOpen = false;

	private:
		static constexpr size_t maxLines = 4000;
		static constexpr size_t maxHistory = 100;

		void AddLine(LineKind in_kind, log::Message in_message);

		// Those the name being typed could be, as they would be typed
		std::vector<std::string> FindNames(std::string_view in_start) const;

		std::deque<Line> lines;
		uint64_t nextNumber = 0;

		// How far through the log it is
		uint64_t readNumber = 0;

		// Kept between frames so that each is not an allocation of its own
		std::vector<log::Message> newMessages;

		std::vector<std::string> typed;
		std::vector<commands::CommandInfo> commands;

		// What was typed before, oldest first. The place is how far back it has gone, from 0 for not at all
		std::deque<std::string> history;
		size_t historyPlace = 0;
		std::string unfinished;
	};
}
