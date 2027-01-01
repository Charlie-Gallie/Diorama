#include "solar/client/Console.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace solar
{
	namespace
	{
		// Only the letters of English. The rest have to match exactly
		char ToLower(char in_letter)
		{
			return in_letter >= 'A' && in_letter <= 'Z' ? static_cast<char>(in_letter - 'A' + 'a') : in_letter;
		}

		// Without what would be drawn as something else
		std::string Clean(std::string_view in_text)
		{
			std::string clean;
			clean.reserve(in_text.size());

			for (const char letter : in_text)
			{
				if (letter == '\t')
				{
					clean += "    ";
				}
				else if (letter != '\r')
				{
					clean += letter;
				}
			}

			return clean;
		}

		bool Contains(std::string_view in_text, std::string_view in_search)
		{
			return std::search(in_text.begin(), in_text.end(), in_search.begin(), in_search.end(), [](char in_left, char in_right)
			{
				return ToLower(in_left) == ToLower(in_right);
			}) != in_text.end();
		}
	}

	bool* ConsoleSettings::GetShown(log::Category in_category)
	{
		switch (in_category)
		{
		case log::Category::CORE:
			return &showCore;

		case log::Category::PLATFORM:
			return &showPlatform;

		case log::Category::RENDER:
			return &showRender;

		case log::Category::MODULES:
			return &showModules;

		case log::Category::WORLD:
			return &showWorld;

		case log::Category::NETWORK:
			return &showNetwork;

		case log::Category::COMMANDS:
			return &showCommands;

		case log::Category::COUNT_:
			break;
		}

		return nullptr;
	}

	void Console::Update()
	{
		log::ReadSince(readNumber, newMessages);

		for (log::Message& message : newMessages)
		{
			AddLine(LineKind::LOG, std::move(message));
		}
	}

	void Console::AddLine(LineKind in_kind, log::Message in_message)
	{
		in_message.text = Clean(in_message.text);
		lines.push_back({ .number = nextNumber++, .kind = in_kind, .message = std::move(in_message) });

		if (lines.size() > maxLines)
		{
			lines.pop_front();
		}
	}

	void Console::Type(std::string_view in_text)
	{
		historyPlace = 0;
		unfinished.clear();

		if (in_text.find_first_not_of(' ') == std::string_view::npos)
		{
			return;
		}

		// The same thing again is not worth going through twice
		if (history.empty() || history.back() != in_text)
		{
			history.emplace_back(in_text);
		}

		if (history.size() > maxHistory)
		{
			history.pop_front();
		}

		AddLine(LineKind::TYPED, { .text = "> " + std::string(in_text) });
		typed.emplace_back(in_text);
	}

	std::vector<std::string> Console::TakeTyped()
	{
		return std::exchange(typed, {});
	}

	void Console::AddReply(commands::ReplyKind in_kind, std::string_view in_text)
	{
		AddLine(in_kind == commands::ReplyKind::REFUSAL ? LineKind::REFUSAL : LineKind::ANSWER, { .text = std::string(in_text) });
	}

	std::vector<std::string> Console::FindNames(std::string_view in_start) const
	{
		const bool isFull = in_start.find(':') != std::string_view::npos;
		std::vector<std::string> names;

		for (const commands::CommandInfo& command : commands)
		{
			const std::string_view shortName = commands::GetShortName(command.name);

			// The short one does nothing by itself if two share it
			const bool isShared = std::count_if(commands.begin(), commands.end(), [&](const commands::CommandInfo& in_other) { return commands::GetShortName(in_other.name) == shortName; }) > 1;

			if ((isFull ? std::string_view(command.name) : shortName).starts_with(in_start))
			{
				names.emplace_back(isFull || isShared ? std::string_view(command.name) : shortName);
			}
		}

		std::sort(names.begin(), names.end());
		return names;
	}

	void Console::Complete(std::string& inout_text)
	{
		// Only the name can be finished, and not once it has been
		if (inout_text.empty() || inout_text.find(' ') != std::string::npos)
		{
			return;
		}

		const std::vector<std::string> names = FindNames(inout_text);

		if (names.empty())
		{
			return;
		}

		if (names.size() == 1)
		{
			inout_text = names.front() + " ";
			return;
		}

		// They are in order, so what the first and the last share they all do
		const std::string& first = names.front();
		const std::string& last = names.back();
		const auto [end, unused] = std::mismatch(first.begin(), first.end(), last.begin(), last.end());
		const std::string shared(first.begin(), end);

		if (shared.size() > inout_text.size() && shared.starts_with(inout_text))
		{
			inout_text = shared;
			return;
		}

		std::string all;

		for (const std::string& name : names)
		{
			all += all.empty() ? "" : "  ";
			all += name;
		}

		AddLine(LineKind::ANSWER, { .text = std::move(all) });
	}

	std::string Console::GetHint(std::string_view in_text) const
	{
		const size_t start = std::min(in_text.find_first_not_of(' '), in_text.size());
		const std::string_view rest = in_text.substr(start);
		const std::string_view name = rest.substr(0, rest.find(' '));

		if (name.empty())
		{
			return {};
		}

		const commands::CommandInfo* found = nullptr;

		for (const commands::CommandInfo& command : commands)
		{
			if (commands::IsNamed(command.name, name))
			{
				if (found != nullptr)
				{
					return found->name + " or " + command.name;
				}

				found = &command;
			}
		}

		if (found != nullptr)
		{
			std::string hint(name);
			hint += found->usage.empty() ? "" : " " + found->usage;
			hint += found->help.empty() ? "" : " - " + found->help;
			return hint;
		}

		// Nothing starts with something that has a word after it
		std::string hint;

		if (name.size() == rest.size())
		{
			for (const std::string& possible : FindNames(name))
			{
				hint += hint.empty() ? "" : "  ";
				hint += possible;
			}
		}

		return hint;
	}

	std::string Console::GoBack(std::string_view in_current)
	{
		if (historyPlace == history.size())
		{
			return std::string(in_current);
		}

		if (historyPlace == 0)
		{
			unfinished = in_current;
		}

		++historyPlace;
		return history[history.size() - historyPlace];
	}

	std::string Console::GoForward(std::string_view in_current)
	{
		if (historyPlace == 0)
		{
			return std::string(in_current);
		}

		--historyPlace;
		return historyPlace == 0 ? unfinished : history[history.size() - historyPlace];
	}

	bool Console::IsShown(const Line& in_line, ConsoleSettings in_settings, std::string_view in_search)
	{
		// What was typed is there to see the answer to, whatever is left out of the log
		if (in_line.kind != LineKind::LOG)
		{
			return in_search.empty() || Contains(in_line.message.text, in_search);
		}

		if (in_line.message.level == log::Level::TRACE && in_settings.showDetails == false)
		{
			return false;
		}

		if (const bool* const shown = in_settings.GetShown(in_line.message.category); shown != nullptr && *shown == false)
		{
			return false;
		}

		return in_search.empty() || Contains(in_line.message.text, in_search);
	}
}
