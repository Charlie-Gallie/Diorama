#pragma once

// Turns values into text with the same {} syntax as std::format. Needs nothing but the standard
// library, so modules compile it into themselves and format exactly as the engine does.
//
// {} takes the next argument and {1} a numbered one, though one string cannot mix the two. {:x} and
// {:X} write an integer in hex, {:.2f} or {:.2} a float to two decimal places, and {{ and }} are
// literal braces. With no precision, a float or double is written in the shortest form that reads back
// as exactly that value of its own type, so 0.1f is written 0.1.
//
// The format string is checked while compiling, so a stray brace, a missing argument or {:x} on a
// float is a build error rather than something a running game finds out

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace solar::text
{
	namespace detail
	{
		enum class Kind : uint8_t
		{
			BOOL,
			CHAR,
			SIGNED,
			UNSIGNED,
			FLOAT,
			DOUBLE,
			STRING,
		};

		// An argument reduced to a plain value, so one ordinary function formats every type. The only
		// code stamped out per call is this conversion, which is what keeps compiling cheap
		struct Argument
		{
			Kind kind = Kind::STRING;
			int64_t signedValue = 0;
			uint64_t unsignedValue = 0;
			float floatValue = 0.0f;
			double doubleValue = 0.0;
			std::string_view string;
		};

		template <typename T>
		consteval Kind KindOf()
		{
			using Plain = std::remove_cvref_t<T>;

			if constexpr (std::is_same_v<Plain, bool>)
			{
				return Kind::BOOL;
			}
			else if constexpr (std::is_same_v<Plain, char>)
			{
				return Kind::CHAR;
			}
			else if constexpr (std::is_integral_v<Plain> && std::is_signed_v<Plain>)
			{
				return Kind::SIGNED;
			}
			else if constexpr (std::is_integral_v<Plain>)
			{
				return Kind::UNSIGNED;
			}
			else if constexpr (std::is_same_v<Plain, float>)
			{
				// Kept apart from double, so 0.1f is written as 0.1 rather than as the double nearest it
				return Kind::FLOAT;
			}
			else if constexpr (std::is_floating_point_v<Plain>)
			{
				return Kind::DOUBLE;
			}
			else
			{
				// An enum lands here too. Cast it, or write the name it stands for
				static_assert(std::is_convertible_v<const Plain&, std::string_view>, "solar::text::Format cannot write this type");
				return Kind::STRING;
			}
		}

		template <typename T>
		Argument MakeArgument(const T& in_value)
		{
			constexpr Kind kind = KindOf<T>();

			Argument argument;
			argument.kind = kind;

			if constexpr (kind == Kind::BOOL || kind == Kind::UNSIGNED)
			{
				argument.unsignedValue = static_cast<uint64_t>(in_value);
			}
			else if constexpr (kind == Kind::CHAR || kind == Kind::SIGNED)
			{
				argument.signedValue = static_cast<int64_t>(in_value);
			}
			else if constexpr (kind == Kind::FLOAT)
			{
				argument.floatValue = in_value;
			}
			else if constexpr (kind == Kind::DOUBLE)
			{
				// long double is written as a double, which is all it is on MSVC and in WebAssembly
				argument.doubleValue = static_cast<double>(in_value);
			}
			else if constexpr (std::is_pointer_v<T>)
			{
				// A null string would otherwise be read as one
				argument.string = in_value != nullptr ? std::string_view(in_value) : std::string_view("(null)");
			}
			else
			{
				argument.string = std::string_view(in_value);
			}

			return argument;
		}

		// One {...} field, after it has been read
		struct Field
		{
			int index = -1; // -1 takes the next argument in order
			bool hex = false;
			bool upperHex = false;
			int precision = -1; // -1 writes the shortest form that reads back exactly
		};

		enum class ParseResult
		{
			OK,
			UNMATCHED_BRACE,
			BAD_OPTION,
		};

		// Reads a field starting just after its opening brace, and moves inout_position to just after
		// its closing one. Shared by the compile time check and the formatting itself, so the two can
		// never disagree about what a field means
		constexpr ParseResult ParseField(std::string_view in_text, size_t& inout_position, Field& out_field)
		{
			size_t position = inout_position;
			out_field = Field{};

			const auto isDigit = [&](size_t in_at)
			{
				return in_at < in_text.size() && in_text[in_at] >= '0' && in_text[in_at] <= '9';
			};

			if (isDigit(position))
			{
				int index = 0;

				while (isDigit(position))
				{
					index = index * 10 + (in_text[position] - '0');

					if (index > 255)
					{
						return ParseResult::BAD_OPTION;
					}

					++position;
				}

				out_field.index = index;
			}

			if (position < in_text.size() && in_text[position] == ':')
			{
				++position;

				if (position < in_text.size() && (in_text[position] == 'x' || in_text[position] == 'X'))
				{
					out_field.hex = true;
					out_field.upperHex = in_text[position] == 'X';
					++position;
				}
				else if (position < in_text.size() && in_text[position] == '.')
				{
					++position;

					// Two digits at most, which also keeps the longest float inside a fixed buffer
					if (isDigit(position) == false)
					{
						return ParseResult::BAD_OPTION;
					}

					int precision = 0;

					for (int digits = 0; isDigit(position); ++digits, ++position)
					{
						if (digits == 2)
						{
							return ParseResult::BAD_OPTION;
						}

						precision = precision * 10 + (in_text[position] - '0');
					}

					out_field.precision = precision;

					// Accepted for familiarity, since std::format spells it {:.2f}
					if (position < in_text.size() && in_text[position] == 'f')
					{
						++position;
					}
				}
			}

			if (position >= in_text.size())
			{
				return ParseResult::UNMATCHED_BRACE;
			}

			if (in_text[position] != '}')
			{
				return ParseResult::BAD_OPTION;
			}

			inout_position = position + 1;

			return ParseResult::OK;
		}

		// Never defined. A check that reaches one fails to compile, and the compiler's message names
		// the function, which names the mistake
		void FormatStringHasAnUnmatchedBrace();
		void FormatStringHasAnUnknownOption();
		void FormatStringUsesAMissingArgument();
		void FormatStringMixesNumberedAndUnnumberedFields();
		void HexNeedsAnInteger();
		void PrecisionNeedsAFloat();

		consteval void Check(std::string_view in_text, const Kind* in_kinds, size_t in_count)
		{
			size_t next = 0;
			bool numbered = false;
			bool unnumbered = false;

			for (size_t position = 0; position < in_text.size();)
			{
				const char character = in_text[position];
				const bool doubled = position + 1 < in_text.size() && in_text[position + 1] == character;

				if ((character == '{' || character == '}') && doubled)
				{
					position += 2;
					continue;
				}

				if (character == '}')
				{
					FormatStringHasAnUnmatchedBrace();
				}

				if (character != '{')
				{
					++position;
					continue;
				}

				++position;

				Field field;
				const ParseResult result = ParseField(in_text, position, field);

				if (result == ParseResult::UNMATCHED_BRACE)
				{
					FormatStringHasAnUnmatchedBrace();
				}
				else if (result == ParseResult::BAD_OPTION)
				{
					FormatStringHasAnUnknownOption();
				}

				size_t index = 0;

				if (field.index < 0)
				{
					unnumbered = true;
					index = next++;
				}
				else
				{
					numbered = true;
					index = static_cast<size_t>(field.index);
				}

				if (numbered && unnumbered)
				{
					FormatStringMixesNumberedAndUnnumberedFields();
				}
				else if (index >= in_count)
				{
					FormatStringUsesAMissingArgument();
				}
				else if (field.hex && in_kinds[index] != Kind::SIGNED && in_kinds[index] != Kind::UNSIGNED)
				{
					HexNeedsAnInteger();
				}
				else if (field.precision >= 0 && in_kinds[index] != Kind::FLOAT && in_kinds[index] != Kind::DOUBLE)
				{
					PrecisionNeedsAFloat();
				}
			}
		}

		inline void AppendArgument(std::string& inout_text, const Argument& in_argument, const Field& in_field)
		{
			switch (in_argument.kind)
			{
			case Kind::BOOL:
				inout_text += in_argument.unsignedValue != 0 ? "true" : "false";
				return;

			case Kind::CHAR:
				inout_text += static_cast<char>(in_argument.signedValue);
				return;

			case Kind::SIGNED:
			case Kind::UNSIGNED:
			{
				// 64 bits in decimal is 20 digits and a sign, and fewer in hex
				char buffer[24];
				const int base = in_field.hex ? 16 : 10;

				const std::to_chars_result result = in_argument.kind == Kind::SIGNED
					? std::to_chars(buffer, buffer + sizeof(buffer), in_argument.signedValue, base)
					: std::to_chars(buffer, buffer + sizeof(buffer), in_argument.unsignedValue, base);

				if (in_field.upperHex)
				{
					for (char* digit = buffer; digit != result.ptr; ++digit)
					{
						if (*digit >= 'a' && *digit <= 'f')
						{
							*digit = static_cast<char>(*digit - 'a' + 'A');
						}
					}
				}

				inout_text.append(buffer, result.ptr);
				return;
			}

			case Kind::FLOAT:
			case Kind::DOUBLE:
			{
				// The largest double is 309 digits before the point, plus a sign, the point and at
				// most 99 after it
				char buffer[416];
				char* const end = buffer + sizeof(buffer);
				std::to_chars_result result{};

				// Each is converted as its own type, since the shortest exact form of a float is
				// usually much shorter than that of the same value held as a double
				if (in_argument.kind == Kind::FLOAT)
				{
					result = in_field.precision < 0
						? std::to_chars(buffer, end, in_argument.floatValue)
						: std::to_chars(buffer, end, in_argument.floatValue, std::chars_format::fixed, in_field.precision);
				}
				else
				{
					result = in_field.precision < 0
						? std::to_chars(buffer, end, in_argument.doubleValue)
						: std::to_chars(buffer, end, in_argument.doubleValue, std::chars_format::fixed, in_field.precision);
				}

				inout_text.append(buffer, result.ptr);
				return;
			}

			case Kind::STRING:
				inout_text += in_argument.string;
				return;
			}
		}

		// Every string reaching here has passed Check, but this still never reads past the end of
		// anything, so a format string from somewhere unchecked could at worst produce odd text
		inline void AppendFormatted(std::string& inout_text, std::string_view in_format, const Argument* in_arguments, size_t in_count)
		{
			size_t next = 0;
			size_t position = 0;

			while (position < in_format.size())
			{
				// Plain text up to the next brace is copied in one go
				const size_t brace = in_format.find_first_of("{}", position);

				if (brace == std::string_view::npos)
				{
					inout_text += in_format.substr(position);
					return;
				}

				inout_text += in_format.substr(position, brace - position);
				position = brace;

				const bool doubled = position + 1 < in_format.size() && in_format[position + 1] == in_format[position];

				if (doubled || in_format[position] == '}')
				{
					inout_text += in_format[position];
					position += doubled ? 2 : 1;
					continue;
				}

				++position;

				Field field;

				if (ParseField(in_format, position, field) != ParseResult::OK)
				{
					inout_text += in_format.substr(brace);
					return;
				}

				const size_t index = field.index < 0 ? next++ : static_cast<size_t>(field.index);

				if (index >= in_count)
				{
					inout_text += "{?}";
					continue;
				}

				AppendArgument(inout_text, in_arguments[index], field);
			}
		}
	}

	// A format string checked against the types of the arguments it will be given. Built implicitly
	// from a string literal, and consteval is what makes the check happen while compiling
	template <typename... Args>
	class FormatString
	{
	public:
		template <typename Text>
			requires std::is_convertible_v<const Text&, std::string_view>
		consteval FormatString(const Text& in_text) :
			text(in_text)
		{
			// The extra entry keeps the array from being empty when there are no arguments
			constexpr detail::Kind kinds[] = { detail::KindOf<Args>()..., detail::Kind::STRING };
			detail::Check(text, kinds, sizeof...(Args));
		}

		std::string_view Get() const
		{
			return text;
		}

	private:
		std::string_view text;
	};

	// type_identity stops the format string taking part in working out Args, so the arguments decide
	// the types and the string is checked against them
	template <typename... Args>
	[[nodiscard]] std::string Format(FormatString<std::type_identity_t<Args>...> in_format, const Args&... in_args)
	{
		const detail::Argument arguments[] = { detail::MakeArgument(in_args)..., detail::Argument{} };

		std::string text;
		detail::AppendFormatted(text, in_format.Get(), arguments, sizeof...(Args));

		return text;
	}
}
