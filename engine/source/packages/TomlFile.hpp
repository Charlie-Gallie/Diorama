#pragma once

#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

// Its errors are returned rather than thrown.
#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

#include "solar/core/Error.hpp"
#include "solar/core/Log.hpp"

// What the readers of a package's files share.
// Everything that is wrong with a file is logged with the line it is on.
namespace solar
{
[[nodiscard]] Error ReadToml(const std::string& in_path, toml::table& out_table);

// A misspelled key would otherwise do nothing at all, without a word.
[[nodiscard]] bool HasOnly(
	const std::string& in_path,
	const toml::table& in_table,
	std::initializer_list<std::string_view> in_keys
);

// Reads a value if it is there and leaves it alone if it is not.
// False if it is there as something else.
template <typename T>
[[nodiscard]] bool ReadValue(
	const std::string& in_path,
	const toml::table& in_table,
	std::string_view in_key,
	std::string_view in_expected,
	T& out_value
)
{
	const toml::node* const node = in_table.get(in_key);

	if (node == nullptr)
	{
		return true;
	}

	const std::optional<T> value = node->value_exact<T>();

	if (value.has_value() == false)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: {} should be {}", in_path, node->source().begin.line, in_key, in_expected);
		return false;
	}

	out_value = *value;

	return true;
}
}
