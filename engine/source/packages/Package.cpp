#include "packages/Package.hpp"

#include "core/PlainName.hpp"
#include "packages/AssetPath.hpp"
#include "packages/BlockFile.hpp"
#include "packages/MaterialFile.hpp"
#include "packages/TomlFile.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "world/BlockTypes.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace solar
{
namespace
{
// The names of a package's blocks or materials. A package need not have any.
[[nodiscard]] Error ListAssets(
	std::string_view in_package,
	std::string_view in_folder,
	std::string_view in_extension,
	std::vector<std::string>& out_names
)
{
	const std::string folder = AssetFolderOf(in_package, in_folder);
	int64_t modified = 0;

	if (filesystem::GetModifiedTime(folder.c_str(), modified) != Error::NONE)
	{
		out_names.clear();
		return Error::NONE;
	}

	return filesystem::ListFiles(folder.c_str(), in_extension, out_names);
}

[[nodiscard]] Error LoadBlocks(std::string_view in_package, world::BlockTypes& inout_blockTypes)
{
	BlockReader reader;
	std::vector<std::string> names;

	if (const Error error = ListAssets(in_package, MATERIAL_FOLDER, MATERIAL_EXTENSION, names); error != Error::NONE)
	{
		return error;
	}

	for (const std::string& name : names)
	{
		const Material* const material = reader.FindMaterial(name, in_package);

		if (material == nullptr)
		{
			return Error::INVALID_DATA;
		}

		inout_blockTypes.AddMaterial(std::string(in_package) + ":" + name, material->family);
	}

	if (const Error error = ListAssets(in_package, BLOCK_FOLDER, BLOCK_EXTENSION, names); error != Error::NONE)
	{
		return error;
	}

	for (const std::string& name : names)
	{
		const std::string fullName = std::string(in_package) + ":" + name;
		BlockFile block;

		if (const Error error = reader.Read(fullName, block); error != Error::NONE)
		{
			return error;
		}

		const bool wasAdded = inout_blockTypes.Add({
			.name = fullName,
			.isSolid = block.isSolid,
			.options = std::make_shared<const world::BlockOptions>(std::move(block.options)),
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

	if (const Error error = LoadBlocks(in_name, inout_blockTypes); error != Error::NONE)
	{
		return error;
	}

	SOLAR_LOG_INFO(CORE, "Loaded the package {} {}, {} modules, {} kinds of block", out_package.name, out_package.version, out_package.modules.size(), inout_blockTypes.GetCount() - 1);

	return Error::NONE;
}
}
