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
			message.text = Clean(message.text);
			lines.push_back({ .number = nextNumber++, .message = std::move(message) });
		}

		while (lines.size() > maxLines)
		{
			lines.pop_front();
		}
	}

	bool Console::IsShown(const Line& in_line, ConsoleSettings in_settings, std::string_view in_search)
	{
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
