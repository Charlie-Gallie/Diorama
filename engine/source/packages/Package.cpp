#include "packages/Package.hpp"

#include "core/PlainName.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "world/BlockTypes.hpp"

// Its errors are returned rather than thrown
#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

namespace solar
{
	namespace
	{
		[[nodiscard]] Error ReadToml(const std::string& in_path, toml::table& out_table)
		{
			filesystem::Buffer file;

			if (filesystem::ReadFile(in_path.c_str(), file) != Error::NONE)
			{
				return Error::FILESYSTEM_FAILURE;
			}

			toml::parse_result parsed = toml::parse(std::string_view(reinterpret_cast<const char*>(file.data), file.bytes), in_path);

			if (parsed.failed())
			{
				SOLAR_LOG_ERR(CORE, "{}:{}: {}", in_path, parsed.error().source().begin.line, parsed.error().description());
				return Error::INVALID_DATA;
			}

			out_table = std::move(parsed).table();

			return Error::NONE;
		}

		// Reads a value if it is there and leaves out_value alone if it is not. False, having said so, if it is
		// there as something else
		template <typename T>
		[[nodiscard]] bool ReadValue(const std::string& in_path, const toml::table& in_table, std::string_view in_key, std::string_view in_expected, T& out_value)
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

		// A misspelt key would otherwise do nothing at all, without a word
		[[nodiscard]] bool HasOnly(const std::string& in_path, const toml::table& in_table, std::initializer_list<std::string_view> in_keys)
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

		[[nodiscard]] Error LoadBlocks(const std::string& in_folder, std::string_view in_package, world::BlockTypes& inout_blockTypes)
		{
			const std::string path = in_folder + "/data/blocks.toml";
			int64_t modified = 0;

			// A package need not have any
			if (filesystem::GetModifiedTime(path.c_str(), modified) != Error::NONE)
			{
				return Error::NONE;
			}

			toml::table file;

			if (const Error error = ReadToml(path, file); error != Error::NONE)
			{
				return error;
			}

			for (const auto& [key, node] : file)
			{
				const std::string_view name = key.str();
				const toml::table* const block = node.as_table();

				if (block == nullptr || IsPlainName(name) == false)
				{
					SOLAR_LOG_ERR(CORE, "{}:{}: {} should be a table named with a to z, 0 to 9 and _ only", path, key.source().begin.line, name);
					return Error::INVALID_DATA;
				}

				int64_t variants = 1;
				bool isSolid = true;
				bool hasRandomTurn = false;

				if (HasOnly(path, *block, { "variants", "solid", "random_turn" }) == false ||
					ReadValue(path, *block, "variants", "a whole number", variants) == false ||
					ReadValue(path, *block, "solid", "true or false", isSolid) == false ||
					ReadValue(path, *block, "random_turn", "true or false", hasRandomTurn) == false)
				{
					return Error::INVALID_DATA;
				}

				if (variants < 1 || variants > world::mostBlockVariants)
				{
					SOLAR_LOG_ERR(CORE, "{}:{}: {} can have 1 to {} variants, not {}", path, key.source().begin.line, name, world::mostBlockVariants, variants);
					return Error::INVALID_DATA;
				}

				const bool wasAdded = inout_blockTypes.Add({
					.name = std::string(in_package) + ":" + std::string(name),
					.patternPath = world::PatternPathOf(std::string(in_package) + ":" + std::string(name)),
					.variants = static_cast<int>(variants),
					.isSolid = isSolid,
					.hasRandomTurn = hasRandomTurn,
				});

				if (wasAdded == false)
				{
					return Error::INVALID_DATA;
				}
			}

			return Error::NONE;
		}
	}

	Error LoadPackage(std::string_view in_name, world::BlockTypes& inout_blockTypes, Package& out_package)
	{
		out_package = {};

		if (IsPlainName(in_name) == false)
		{
			SOLAR_LOG_ERR(CORE, "A package cannot be called {}, only a to z, 0 to 9 and _ are allowed", in_name);
			return Error::INVALID_DATA;
		}

		// Their commands are called that, as in server:stop
		if (in_name == "server" || in_name == "client")
		{
			SOLAR_LOG_ERR(CORE, "A package cannot be called {}, as that is what the game's own commands go by", in_name);
			return Error::INVALID_DATA;
		}

		const std::string folder = "game/" + std::string(in_name);
		const std::string path = folder + "/package.toml";

		toml::table file;

		if (const Error error = ReadToml(path, file); error != Error::NONE)
		{
			return error;
		}

		out_package.name = in_name;

		std::string generator;

		if (HasOnly(path, file, { "version", "modules", "generator" }) == false ||
			ReadValue(path, file, "version", "text", out_package.version) == false ||
			ReadValue(path, file, "generator", "text", generator) == false)
		{
			return Error::INVALID_DATA;
		}

		if (const toml::node* const modules = file.get("modules"))
		{
			if (modules->is_array() == false)
			{
				SOLAR_LOG_ERR(CORE, "{}:{}: modules should be a list of names", path, modules->source().begin.line);
				return Error::INVALID_DATA;
			}

			for (const toml::node& module : *modules->as_array())
			{
				const std::optional<std::string_view> name = module.value_exact<std::string_view>();

				if (name.has_value() == false || IsPlainName(*name) == false)
				{
					SOLAR_LOG_ERR(CORE, "{}:{}: a module should be a name of a to z, 0 to 9 and _ only", path, module.source().begin.line);
					return Error::INVALID_DATA;
				}

				out_package.modules.push_back(out_package.name + "/" + std::string(*name));
			}
		}

		if (generator.empty() == false)
		{
			out_package.generator = out_package.name + "/" + generator;

			if (std::find(out_package.modules.begin(), out_package.modules.end(), out_package.generator) == out_package.modules.end())
			{
				SOLAR_LOG_ERR(CORE, "{}: the generator {} is not one of its modules", path, generator);
				return Error::INVALID_DATA;
			}
		}

		if (const Error error = LoadBlocks(folder, in_name, inout_blockTypes); error != Error::NONE)
		{
			return error;
		}

		SOLAR_LOG_INFO(CORE, "Loaded the package {} {}, {} modules, {} kinds of block", out_package.name, out_package.version, out_package.modules.size(), inout_blockTypes.GetCount() - 1);

		return Error::NONE;
	}
}
