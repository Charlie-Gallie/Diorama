#pragma once

#include "solar/commands/Commands.hpp"
#include "solar/core/DVec3.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace solar::commands
{
	inline constexpr size_t mostLineBytes = 1000;

	// Whether it is short enough to be a command, and proper UTF-8 with nothing in it that could move the cursor about or
	// change colours in a terminal it is written to
	bool IsPlainLine(std::string_view in_text);

	// The first word, without the spaces before it. inout_line keeps the rest
	std::string_view TakeName(std::string_view& inout_line);

	// Puts quotes around text for use in an error message, and shortens it if it is long.
	std::string Quote(std::string_view in_text);

	void SkipSpaces(std::string_view& inout_text);

	// Takes the next word and the spaces after it, or everything between quotes.
	// Inside quotes, \" stands for " and \\ stands for \.
	// Fails if the quotes never end.
	[[nodiscard]] bool TryTakeWord(std::string_view& inout_text, std::string& out_word);

	// Accepts any integer type, float or double.
	// NaN and infinity are refused.
	template <typename T>
	[[nodiscard]] bool TryParseNumber(std::string_view in_word, T& out_value, std::string& out_problem);

	[[nodiscard]] bool TryParseSwitch(std::string_view in_word, bool& out_value, std::string& out_problem);

	// Accepts a number, or ~ followed by an optional distance from in_origin.
	[[nodiscard]] bool TryParseCoordinate(
		std::string_view in_word,
		std::optional<double> in_origin,
		double& out_value,
		std::string& out_problem
	);

	// A parameter as it is shown in the help, such as <place>
	struct NamedParameter
	{
		detail::Parameter parameter;
		std::string name;
	};

	// Turns what was typed after the name into the values detail::Handler takes. False if it does not fit, with why in
	// out_problem. in_origin is what ~ is measured from, if anything
	[[nodiscard]] bool Parse(
		std::string_view in_text,
		std::span<const NamedParameter> in_parameters,
		const std::optional<DVec3>& in_origin,
		std::vector<uint8_t>& out_values,
		std::string& out_problem
	);
}
