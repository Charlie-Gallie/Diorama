#include "packages/TomlFile.hpp"

#include <algorithm>
#include <utility>

#include "solar/core/Filesystem.hpp"

namespace solar
{
Error ReadToml(const std::string& in_path, toml::table& out_table)
{
	filesystem::Buffer file;

	if (const Error error = filesystem::ReadFile(in_path.c_str(), file); error != Error::NONE)
	{
		return error;
	}

	const std::string_view text(reinterpret_cast<const char*>(file.data), file.bytes);
	toml::parse_result parsed = toml::parse(text, in_path);

	if (parsed.failed())
	{
		const toml::parse_error& error = parsed.error();

		SOLAR_LOG_ERR(CORE, "{}:{}: {}", in_path, error.source().begin.line, error.description());
		return Error::INVALID_DATA;
	}

	out_table = std::move(parsed).table();

	return Error::NONE;
}

bool HasOnly(
	const std::string& in_path,
	const toml::table& in_table,
	std::initializer_list<std::string_view> in_keys
)
{
	for (const auto& [key, node] : in_table)
	{
		if (std::find(in_keys.begin(), in_keys.end(), key.str()) == in_keys.end())
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: nothing is called {}", in_path, key.source().begin.line, key.str());
			return false;
		}
	}

	return true;
}
}
