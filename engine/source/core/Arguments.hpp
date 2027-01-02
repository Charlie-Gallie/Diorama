#pragma once

#include "solar/core/Log.hpp"

#include <charconv>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace solar
{
// What a world is called unless --world says otherwise.
inline constexpr std::string_view DEFAULT_WORLD = "world";

// Reads the number out of an argument such as --seed=123, where in_name is "--seed=". False if it is some
// other argument. One that is not a number is reported, and out_value stays as it was
inline bool ReadArgument(std::string_view in_argument, std::string_view in_name, uint64_t& out_value)
{
	if (in_argument.starts_with(in_name) == false)
	{
		return false;
	}

	const std::string_view text = in_argument.substr(in_name.size());
	uint64_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);

	if (error != std::errc() || end != text.data() + text.size())
	{
		SOLAR_LOG_WARN(CORE, "{} should be a whole number, not {}", in_name, text);
		return true;
	}

	out_value = value;

	return true;
}
}
