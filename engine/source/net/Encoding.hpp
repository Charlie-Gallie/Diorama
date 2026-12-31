#pragma once

// Turns plain structs into bytes for the network and back, using nothing but the struct itself, as Boost.PFR
// finds the fields. Fields follow one another in order with no gaps, lowest byte first.
//
// Reading trusts nothing. Every size is checked against what is left, a bool is 0 or 1, an enum is one of its values
// and a number with a fraction is finite, so whoever gets the struct only has to ask whether it makes sense.
//
// Fields have to be fixed-size types, such as int32_t rather than long, as the other end may be another platform

#include <boost/pfr.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

namespace solar::net
{
	template <typename T>
	inline constexpr bool isList = false;

	template <typename T>
	inline constexpr bool isList<std::vector<T>> = true;

	static_assert(std::endian::native == std::endian::little, "Numbers are copied as they are, so a big endian machine needs them turned round");

	template <typename T>
	void Write(const T& in_value, std::vector<uint8_t>& inout_bytes)
	{
		if constexpr (std::is_same_v<T, bool>)
		{
			inout_bytes.push_back(in_value ? 1 : 0);
		}
		else if constexpr (std::is_arithmetic_v<T>)
		{
			static_assert(!std::is_same_v<T, long double> && !std::is_same_v<T, wchar_t>, "This is a different size on other platforms");

			const uint8_t* const start = reinterpret_cast<const uint8_t*>(&in_value);
			inout_bytes.insert(inout_bytes.end(), start, start + sizeof(T));
		}
		else if constexpr (std::is_enum_v<T>)
		{
			Write(static_cast<std::underlying_type_t<T>>(in_value), inout_bytes);
		}
		else if constexpr (std::is_same_v<T, std::string>)
		{
			Write(static_cast<uint32_t>(in_value.size()), inout_bytes);
			inout_bytes.insert(inout_bytes.end(), in_value.begin(), in_value.end());
		}
		else if constexpr (isList<T>)
		{
			Write(static_cast<uint32_t>(in_value.size()), inout_bytes);

			if constexpr (std::is_same_v<T, std::vector<uint8_t>>)
			{
				inout_bytes.insert(inout_bytes.end(), in_value.begin(), in_value.end());
			}
			else
			{
				for (const auto& item : in_value)
				{
					Write(item, inout_bytes);
				}
			}
		}
		else
		{
			static_assert(std::is_aggregate_v<T>, "This type cannot be sent yet");
			boost::pfr::for_each_field(in_value, [&](const auto& in_field) { Write(in_field, inout_bytes); });
		}
	}

	// Takes the value off the front of inout_bytes. False if what is there is not one
	template <typename T>
	[[nodiscard]] bool Read(std::span<const uint8_t>& inout_bytes, T& out_value)
	{
		if constexpr (std::is_same_v<T, bool>)
		{
			uint8_t byte = 0;

			if (Read(inout_bytes, byte) == false || byte > 1)
			{
				return false;
			}

			out_value = byte == 1;
			return true;
		}
		else if constexpr (std::is_arithmetic_v<T>)
		{
			if (inout_bytes.size() < sizeof(T))
			{
				return false;
			}

			std::memcpy(&out_value, inout_bytes.data(), sizeof(T));
			inout_bytes = inout_bytes.subspan(sizeof(T));

			if constexpr (std::is_floating_point_v<T>)
			{
				return std::isfinite(out_value);
			}
			else
			{
				return true;
			}
		}
		else if constexpr (std::is_enum_v<T>)
		{
			static_assert(requires { T::COUNT_; }, "An enum that is sent needs COUNT_ after its last value");
			static_assert(std::is_unsigned_v<std::underlying_type_t<T>>, "An enum that is sent needs an unsigned type of its own, such as uint8_t");

			std::underlying_type_t<T> value{};

			if (Read(inout_bytes, value) == false || value >= static_cast<std::underlying_type_t<T>>(T::COUNT_))
			{
				return false;
			}

			out_value = static_cast<T>(value);
			return true;
		}
		else if constexpr (std::is_same_v<T, std::string>)
		{
			uint32_t length = 0;

			if (Read(inout_bytes, length) == false || length > inout_bytes.size())
			{
				return false;
			}

			out_value.assign(reinterpret_cast<const char*>(inout_bytes.data()), length);
			inout_bytes = inout_bytes.subspan(length);
			return true;
		}
		else if constexpr (isList<T>)
		{
			uint32_t count = 0;

			// Nothing takes less than a byte, so more than are left is a lie, and not worth making room for
			if (Read(inout_bytes, count) == false || count > inout_bytes.size())
			{
				return false;
			}

			if constexpr (std::is_same_v<T, std::vector<uint8_t>>)
			{
				out_value.assign(inout_bytes.begin(), inout_bytes.begin() + static_cast<std::ptrdiff_t>(count));
				inout_bytes = inout_bytes.subspan(count);
				return true;
			}
			else
			{
				out_value.clear();
				out_value.resize(count);
				return std::all_of(out_value.begin(), out_value.end(), [&](auto& inout_item) { return Read(inout_bytes, inout_item); });
			}
		}
		else
		{
			static_assert(std::is_aggregate_v<T>, "This type cannot be sent yet");

			bool isValid = true;
			boost::pfr::for_each_field(out_value, [&](auto& inout_field) { isValid = isValid && Read(inout_bytes, inout_field); });
			return isValid;
		}
	}
}
