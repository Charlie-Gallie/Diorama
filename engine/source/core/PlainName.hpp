#pragma once

#include <algorithm>
#include <string_view>

namespace solar
{
	// Names end up in file paths, saves and messages, so they are kept plain
	inline bool IsPlainName(std::string_view in_name)
	{
		return in_name.empty() == false && std::all_of(in_name.begin(), in_name.end(), [](char in_letter)
		{
			return (in_letter >= 'a' && in_letter <= 'z') || (in_letter >= '0' && in_letter <= '9') || in_letter == '_';
		});
	}
}
