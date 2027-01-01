#include "commands/Parse.hpp"

#include "solar/text/Format.hpp"
#include "world/WorldLimits.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>
#include <type_traits>

namespace solar::commands
{
	namespace
	{
		using detail::Kind;

		// Everything that wrong text is quoted in is for one line
		constexpr size_t mostQuoted = 40;

		template <typename T>
		void Write(const T& in_value, std::vector<uint8_t>& inout_values)
		{
			const uint8_t* const start = reinterpret_cast<const uint8_t*>(&in_value);
			inout_values.insert(inout_values.end(), start, start + sizeof(T));
		}

		template <typename T>
		bool AddNumber(std::string_view in_word, std::vector<uint8_t>& inout_values, std::string& out_problem)
		{
			T value{};

			if (TryParseNumber(in_word, value, out_problem) == false)
			{
				return false;
			}

			Write(value, inout_values);
			return true;
		}

		bool AddSwitch(std::string_view in_word, std::vector<uint8_t>& inout_values, std::string& out_problem)
		{
			bool isOn = false;

			if (TryParseSwitch(in_word, isOn, out_problem) == false)
			{
				return false;
			}

			Write(isOn, inout_values);
			return true;
		}

		void AddText(std::string_view in_text, std::vector<uint8_t>& inout_values)
		{
			Write(static_cast<uint32_t>(in_text.size()), inout_values);
			inout_values.insert(inout_values.end(), in_text.begin(), in_text.end());
		}

		bool AddPosition(std::string& inout_word, std::string_view& inout_text, const std::optional<DVec3>& in_origin, std::vector<uint8_t>& inout_values, std::string& out_problem)
		{
			const DVec3 origin = in_origin.value_or(DVec3{});
			const std::array<double, 3> origins = { origin.x, origin.y, origin.z };
			std::array<double, 3> numbers{};

			for (size_t axis = 0; axis < numbers.size(); ++axis)
			{
				if (axis > 0 && (inout_text.empty() || TryTakeWord(inout_text, inout_word) == false))
				{
					out_problem = "a position is three numbers";
					return false;
				}

				std::optional<double> start;

				if (in_origin.has_value())
				{
					start = origins[axis];
				}

				if (TryParseCoordinate(inout_word, start, numbers[axis], out_problem) == false)
				{
					return false;
				}
			}

			const Position position = { numbers[0], numbers[1], numbers[2] };

			if (world::IsInWorld(position) == false)
			{
				out_problem = "that is outside the world";
				return false;
			}

			Write(position, inout_values);
			return true;
		}

		bool AddValue(Kind in_kind, std::string& inout_word, std::string_view& inout_text, const std::optional<DVec3>& in_origin, std::vector<uint8_t>& inout_values, std::string& out_problem)
		{
			switch (in_kind)
			{
			case Kind::SWITCH:
				return AddSwitch(inout_word, inout_values, out_problem);

			case Kind::INT8:
				return AddNumber<int8_t>(inout_word, inout_values, out_problem);

			case Kind::INT16:
				return AddNumber<int16_t>(inout_word, inout_values, out_problem);

			case Kind::INT32:
				return AddNumber<int32_t>(inout_word, inout_values, out_problem);

			case Kind::INT64:
				return AddNumber<int64_t>(inout_word, inout_values, out_problem);

			case Kind::UINT8:
				return AddNumber<uint8_t>(inout_word, inout_values, out_problem);

			case Kind::UINT16:
				return AddNumber<uint16_t>(inout_word, inout_values, out_problem);

			case Kind::UINT32:
				return AddNumber<uint32_t>(inout_word, inout_values, out_problem);

			case Kind::UINT64:
				return AddNumber<uint64_t>(inout_word, inout_values, out_problem);

			case Kind::FLOAT:
				return AddNumber<float>(inout_word, inout_values, out_problem);

			case Kind::DOUBLE:
				return AddNumber<double>(inout_word, inout_values, out_problem);

			case Kind::TEXT:
				AddText(inout_word, inout_values);
				return true;

			case Kind::POSITION:
				return AddPosition(inout_word, inout_text, in_origin, inout_values, out_problem);

			case Kind::COUNT_:
				break;
			}

			out_problem = "this kind of parameter cannot be typed";
			return false;
		}

		// How many bytes the letter at the front takes, or 0 if it is not a proper one
		size_t LetterBytes(std::string_view in_text, char32_t& out_letter)
		{
			const auto byte = [&](size_t in_index) { return static_cast<unsigned char>(in_text[in_index]); };

			const size_t length = byte(0) < 0x80 ? 1 : ((byte(0) & 0xE0) == 0xC0 ? 2 : ((byte(0) & 0xF0) == 0xE0 ? 3 : ((byte(0) & 0xF8) == 0xF0 ? 4 : 0)));

			if (length == 0 || length > in_text.size())
			{
				return 0;
			}

			out_letter = length == 1 ? byte(0) : byte(0) & (0x7Fu >> length);

			for (size_t index = 1; index < length; ++index)
			{
				if ((byte(index) & 0xC0) != 0x80)
				{
					return 0;
				}

				out_letter = (out_letter << 6) | (byte(index) & 0x3Fu);
			}

			constexpr std::array<char32_t, 5> least = { 0, 0, 0x80, 0x800, 0x10000 };
			const bool isHalf = out_letter >= 0xD800 && out_letter <= 0xDFFF;

			return out_letter < least[length] || out_letter > 0x10FFFF || isHalf ? 0 : length;
		}
	}

	std::string Quote(std::string_view in_text)
	{
		// The top two bits of a byte are 10 when it continues a UTF-8 character.
		constexpr unsigned char continuationMask = 0xC0;
		constexpr unsigned char continuationBits = 0x80;
		size_t end = mostQuoted;

		if (in_text.size() <= mostQuoted)
		{
			return text::Format("\"{}\"", in_text);
		}

		while (end > 0 && (static_cast<unsigned char>(in_text[end]) & continuationMask) == continuationBits)
		{
			--end;
		}

		return text::Format("\"{}...\"", in_text.substr(0, end));
	}

	void SkipSpaces(std::string_view& inout_text)
	{
		inout_text.remove_prefix(std::min(inout_text.find_first_not_of(' '), inout_text.size()));
	}

	bool TryTakeWord(std::string_view& inout_text, std::string& out_word)
	{
		SkipSpaces(inout_text);
		out_word.clear();

		if (inout_text.starts_with('"') == false)
		{
			const size_t length = std::min(inout_text.find(' '), inout_text.size());
			out_word = inout_text.substr(0, length);
			inout_text.remove_prefix(length);
			SkipSpaces(inout_text);
			return true;
		}

		for (size_t index = 1; index < inout_text.size(); ++index)
		{
			const std::string_view rest = inout_text.substr(index);
			const bool isEscape = rest.starts_with("\\\"") || rest.starts_with("\\\\");

			if (rest.starts_with('"'))
			{
				inout_text.remove_prefix(index + 1);
				SkipSpaces(inout_text);
				return true;
			}

			index += isEscape ? 1 : 0;
			out_word += inout_text[index];
		}

		return false;
	}

	template <typename T>
	bool TryParseNumber(std::string_view in_word, T& out_value, std::string& out_problem)
	{
		constexpr bool isWhole = std::is_integral_v<T>;
		const char* const end = in_word.data() + in_word.size();
		const std::from_chars_result result = std::from_chars(in_word.data(), end, out_value);
		const bool isOutOfRange = result.ec == std::errc::result_out_of_range;
		bool isNumber = in_word.empty() == false && result.ptr == end && (result.ec == std::errc{} || isOutOfRange);

		// from_chars also accepts "inf" and "nan", which no command should have to handle.
		if constexpr (isWhole == false)
		{
			isNumber = isNumber && (isOutOfRange || std::isfinite(out_value));
		}

		// from_chars accepts no sign for an unsigned type, which would report that -5 is not a number.
		if constexpr (std::is_unsigned_v<T>)
		{
			int64_t negative = 0;
			const std::from_chars_result asSigned = std::from_chars(in_word.data(), end, negative);

			if (in_word.starts_with('-') && in_word.size() > 1 && asSigned.ptr == end)
			{
				out_problem = text::Format("{} is less than 0", Quote(in_word));
				return false;
			}
		}

		if (isNumber == false)
		{
			double decimal = 0.0;
			const std::from_chars_result asDecimal = std::from_chars(in_word.data(), end, decimal);
			const bool isWholeWord = in_word.empty() == false && asDecimal.ptr == end;
			const bool isDecimal = isWholeWord && asDecimal.ec == std::errc{} && std::isfinite(decimal);

			out_problem = text::Format("{} is not a {}", Quote(in_word), isDecimal ? "whole number" : "number");
			return false;
		}

		if (isOutOfRange)
		{
			if constexpr (isWhole)
			{
				constexpr T least = std::numeric_limits<T>::min();
				constexpr T most = std::numeric_limits<T>::max();
				out_problem = text::Format("{} is not between {} and {}", Quote(in_word), least, most);
			}
			else
			{
				out_problem = text::Format("{} is too large or too small a number", Quote(in_word));
			}

			return false;
		}

		return true;
	}

	template bool TryParseNumber(std::string_view, int8_t&, std::string&);
	template bool TryParseNumber(std::string_view, int16_t&, std::string&);
	template bool TryParseNumber(std::string_view, int32_t&, std::string&);
	template bool TryParseNumber(std::string_view, int64_t&, std::string&);
	template bool TryParseNumber(std::string_view, uint8_t&, std::string&);
	template bool TryParseNumber(std::string_view, uint16_t&, std::string&);
	template bool TryParseNumber(std::string_view, uint32_t&, std::string&);
	template bool TryParseNumber(std::string_view, uint64_t&, std::string&);
	template bool TryParseNumber(std::string_view, float&, std::string&);
	template bool TryParseNumber(std::string_view, double&, std::string&);

	bool TryParseSwitch(std::string_view in_word, bool& out_value, std::string& out_problem)
	{
		out_value = in_word == "on" || in_word == "true" || in_word == "yes" || in_word == "1";

		if (out_value == false && in_word != "off" && in_word != "false" && in_word != "no" && in_word != "0")
		{
			out_problem = text::Format("{} is neither on nor off", Quote(in_word));
			return false;
		}

		return true;
	}

	bool TryParseCoordinate(
		std::string_view in_word,
		std::optional<double> in_origin,
		double& out_value,
		std::string& out_problem
	)
	{
		const bool isRelative = in_word.starts_with('~');
		const std::string_view number = in_word.substr(isRelative ? 1 : 0);

		if (isRelative && in_origin.has_value() == false)
		{
			out_problem = "~ is measured from your character, and you have none";
			return false;
		}

		out_value = 0.0;

		// A ~ by itself is no distance from the origin.
		if ((isRelative == false || number.empty() == false) && TryParseNumber(number, out_value, out_problem) == false)
		{
			return false;
		}

		out_value += isRelative ? *in_origin : 0.0;
		return true;
	}

	bool IsPlainLine(std::string_view in_text)
	{
		if (in_text.size() > mostLineBytes)
		{
			return false;
		}

		while (in_text.empty() == false)
		{
			char32_t letter = 0;
			const size_t length = LetterBytes(in_text, letter);

			if (length == 0 || letter < 0x20 || (letter >= 0x7F && letter < 0xA0))
			{
				return false;
			}

			in_text.remove_prefix(length);
		}

		return true;
	}

	std::string_view TakeName(std::string_view& inout_line)
	{
		SkipSpaces(inout_line);

		const std::string_view name = inout_line.substr(0, inout_line.find(' '));
		inout_line.remove_prefix(name.size());
		SkipSpaces(inout_line);

		return name;
	}

	bool Parse(std::string_view in_text, std::span<const NamedParameter> in_parameters, const std::optional<DVec3>& in_origin, std::vector<uint8_t>& out_values, std::string& out_problem)
	{
		out_values.clear();
		SkipSpaces(in_text);
		in_text = in_text.substr(0, in_text.find_last_not_of(' ') + 1);

		std::string word;

		for (size_t index = 0; index < in_parameters.size(); ++index)
		{
			const auto& [parameter, name] = in_parameters[index];

			if (in_text.empty())
			{
				if (parameter.isOptional == false)
				{
					out_problem = text::Format("it needs {}", name);
					return false;
				}

				Write(false, out_values);
				continue;
			}

			if (parameter.isOptional)
			{
				Write(true, out_values);
			}

			const std::string_view rest = in_text;

			if (TryTakeWord(in_text, word) == false)
			{
				out_problem = "the quotes never end";
				return false;
			}

			// Text at the end needs no quotes, and is only taken out of them if there is nothing outside them
			if (parameter.kind == Kind::TEXT && index + 1 == in_parameters.size() && in_text.empty() == false)
			{
				word = rest;
				in_text = {};
			}

			if (AddValue(parameter.kind, word, in_text, in_origin, out_values, out_problem) == false)
			{
				return false;
			}
		}

		if (in_text.empty() == false)
		{
			out_problem = text::Format("there is no use for {}", Quote(in_text));
			return false;
		}

		return true;
	}
}
