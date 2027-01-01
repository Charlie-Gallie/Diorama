#pragma once

#include <string>
#include <string_view>

namespace solar::commands
{
	// What somebody who may use a command is told about it
	struct CommandInfo
	{
		// In full, such as base:teleport
		std::string name;

		// What to type after it, such as <place> [how far], or empty if nothing
		std::string usage;

		std::string help;
	};

	// Without who it is from
	inline std::string_view GetShortName(std::string_view in_fullName)
	{
		return in_fullName.substr(in_fullName.find(':') + 1);
	}

	// Whether somebody who typed this could mean it, in full or not
	inline bool IsNamed(std::string_view in_fullName, std::string_view in_typed)
	{
		return in_typed == in_fullName || in_typed == GetShortName(in_fullName);
	}
}
