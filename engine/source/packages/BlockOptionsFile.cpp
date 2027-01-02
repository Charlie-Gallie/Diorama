#include "packages/BlockOptionsFile.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "core/PlainName.hpp"
#include "solar/core/Log.hpp"

namespace solar
{
namespace
{
constexpr std::array<std::string_view, 3> CONDITIONS = { WEAR_OPTION, MOSS_OPTION, PAINT_OPTION };

// The name of the only list of drawings, where there is nothing to choose between.
constexpr std::string_view ONLY_DRAWINGS = "all";

uint32_t LineOf(const toml::node& in_node)
{
	return in_node.source().begin.line;
}

// One text, or a list of them.
[[nodiscard]] bool ReadTexts(
	const std::string& in_path,
	const toml::node& in_node,
	std::string_view in_what,
	std::vector<std::string>& out_texts
)
{
	if (const std::optional<std::string> text = in_node.value_exact<std::string>(); text.has_value())
	{
		out_texts.push_back(*text);
	}
	else if (const toml::array* const list = in_node.as_array(); list != nullptr)
	{
		for (const toml::node& node : *list)
		{
			out_texts.push_back(node.value_exact<std::string>().value_or(""));
		}
	}

	if (out_texts.empty() || std::find(out_texts.begin(), out_texts.end(), "") != out_texts.end())
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: {} should be a name or a list of names", in_path, LineOf(in_node), in_what);
		return false;
	}

	return true;
}

// Which material a part has in the file, which is what it is unless another is chosen.
std::string WrittenMaterialOf(const toml::table& in_file, const BlockPart& in_part, std::string_view in_package)
{
	const std::string name = in_file["parts"][in_part.name]["material"].value_or(std::string());
	const std::string prefix = std::string(in_package) + ":";

	return name.starts_with(prefix) ? name.substr(prefix.size()) : name;
}

// The materials that one value stands for, one for each part.
[[nodiscard]] bool ReadPartMaterials(
	const std::string& in_path,
	std::string_view in_package,
	const toml::node& in_node,
	size_t in_partCount,
	BlockReader& inout_reader,
	std::vector<std::string>& out_materials
)
{
	if (ReadTexts(in_path, in_node, "materials", out_materials) == false)
	{
		return false;
	}

	if (out_materials.size() != in_partCount)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: this needs a material for each of {} parts", in_path, LineOf(in_node), in_partCount
		);
		return false;
	}

	for (const std::string& name : out_materials)
	{
		if (inout_reader.FindMaterial(name, in_package) == nullptr)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: there is no usable material called \"{}\"", in_path, LineOf(in_node), name);
			return false;
		}
	}

	return true;
}

// Every value of an option that lists its materials. The first has to be what the block is made of as written.
[[nodiscard]] bool ReadMaterialValues(
	const std::string& in_path,
	std::string_view in_package,
	const toml::node& in_node,
	const std::vector<std::string>& in_written,
	BlockReader& inout_reader,
	PartOption& inout_partOption,
	world::BlockOption& inout_option
)
{
	const toml::table* const values = in_node.as_table();

	if (values == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: materials should be like {{ dry = \"sand\" }}", in_path, LineOf(in_node));
		return false;
	}

	for (const auto& [name, node] : *values)
	{
		std::vector<std::string> materials;

		if (IsPlainName(name.str()) == false)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: {} is not a plain name", in_path, name.source().begin.line, name.str());
			return false;
		}

		if (ReadPartMaterials(in_path, in_package, node, in_written.size(), inout_reader, materials) == false)
		{
			return false;
		}

		const bool isFirst = materials == in_written;
		const auto place = isFirst ? inout_option.values.begin() : inout_option.values.end();
		inout_option.values.insert(place, std::string(name.str()));
		inout_partOption.materials.emplace(name.str(), std::move(materials));
	}

	if (inout_option.values.empty() || inout_partOption.materials.at(inout_option.values.front()) != in_written)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: one of these has to be what the parts are made of under [parts]", in_path, LineOf(in_node)
		);
		return false;
	}

	return true;
}

[[nodiscard]] bool ReadPartOption(
	const std::string& in_path,
	std::string_view in_package,
	const toml::table& in_file,
	const toml::table& in_option,
	BlockReader& inout_reader,
	BlockFile& inout_block,
	world::BlockOption& inout_option
)
{
	const toml::node* const materials = in_option.get("materials");
	const uint32_t line = LineOf(in_option);

	std::vector<std::string> partNames;

	if (ReadTexts(in_path, *in_option.get("part"), "part", partNames) == false ||
		ReadValue(in_path, in_option, "family", "text", inout_option.family) == false)
	{
		return false;
	}

	if (inout_option.family.empty() == (materials == nullptr))
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: {} needs a family or materials", in_path, line, inout_option.name);
		return false;
	}

	PartOption& partOption = inout_block.partOptions.emplace_back();
	partOption.name = inout_option.name;

	std::vector<std::string> written;

	for (const std::string& name : partNames)
	{
		const auto part = std::find_if(inout_block.parts.begin(), inout_block.parts.end(), [&](const BlockPart& in_part)
		{
			return in_part.name == name;
		});

		if (part == inout_block.parts.end() || part->material.family.empty())
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: there is no part called \"{}\" with a material", in_path, line, name);
			return false;
		}

		partOption.parts.push_back(static_cast<size_t>(part - inout_block.parts.begin()));
		written.push_back(WrittenMaterialOf(in_file, *part, in_package));

		// All of them are made of the one that is chosen, so they have to start as one too.
		if (materials == nullptr && (part->material.family != inout_option.family || written.back() != written.front()))
		{
			SOLAR_LOG_ERR(
				CORE, "{}:{}: {} should be made of one material of the family {}",
				in_path, line, name, inout_option.family
			);
			return false;
		}
	}

	if (materials == nullptr)
	{
		inout_option.values.push_back(written.front());
		return true;
	}

	return ReadMaterialValues(in_path, in_package, *materials, written, inout_reader, partOption, inout_option);
}

[[nodiscard]] bool ReadDrawingOption(
	const std::string& in_path,
	const toml::node& in_drawings,
	BlockFile& inout_block,
	world::BlockOption& inout_option
)
{
	if (ReadTexts(in_path, in_drawings, "drawings", inout_option.values) == false)
	{
		return false;
	}

	if (inout_block.drawingOption.empty() == false)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: only one option can choose the drawings", in_path, LineOf(in_drawings));
		return false;
	}

	for (const std::string& name : inout_option.values)
	{
		const auto isNamed = [&name](const DrawingSet& in_set)
		{
			return in_set.name == name;
		};

		if (std::none_of(inout_block.drawings.begin(), inout_block.drawings.end(), isNamed))
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: there are no drawings called {}", in_path, LineOf(in_drawings), name);
			return false;
		}
	}

	inout_block.drawingOption = inout_option.name;

	return true;
}

[[nodiscard]] bool ReadOption(
	const std::string& in_path,
	std::string_view in_package,
	const toml::table& in_file,
	const toml::key& in_name,
	const toml::node& in_node,
	BlockReader& inout_reader,
	BlockFile& inout_block
)
{
	const toml::table* const option = in_node.as_table();
	const uint32_t line = in_name.source().begin.line;

	if (option == nullptr || IsPlainName(in_name.str()) == false)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: an option should be a plain name, with a part or drawings", in_path, line);
		return false;
	}

	if (HasOnly(in_path, *option, { "part", "family", "materials", "drawings" }) == false)
	{
		return false;
	}

	const toml::node* const drawings = option->get("drawings");

	// Either a part with a family or materials, or drawings alone.
	if ((option->get("part") == nullptr) == (drawings == nullptr) || (drawings != nullptr && option->size() != 1))
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: {} should have a part or drawings", in_path, line, in_name.str());
		return false;
	}

	world::BlockOption added;
	added.name = in_name.str();

	const bool isRead = drawings != nullptr
		? ReadDrawingOption(in_path, *drawings, inout_block, added)
		: ReadPartOption(in_path, in_package, in_file, *option, inout_reader, inout_block, added);

	inout_block.options.options.push_back(std::move(added));

	return isRead;
}

// The options that come with the materials.
void AddConditions(const std::vector<std::string>& in_without, BlockFile& inout_block)
{
	const auto isWanted = [&in_without](std::string_view in_name)
	{
		return std::find(in_without.begin(), in_without.end(), in_name) == in_without.end();
	};

	const auto hasFamily = [&inout_block](std::initializer_list<std::string_view> in_families)
	{
		return std::any_of(inout_block.parts.begin(), inout_block.parts.end(), [&](const BlockPart& in_part)
		{
			return std::find(in_families.begin(), in_families.end(), in_part.material.family) != in_families.end();
		});
	};

	const bool hasUnder = std::any_of(inout_block.parts.begin(), inout_block.parts.end(), [](const BlockPart& in_part)
	{
		return in_part.under >= 0;
	});

	std::vector<world::BlockOption>& options = inout_block.options.options;

	if (isWanted(WEAR_OPTION) && (hasUnder || hasFamily({ "stone", "plaster", "wood", "metal", "cloth" })))
	{
		options.push_back({ .name = std::string(WEAR_OPTION), .values = { "new", "worn", "old", "bare" } });
	}

	if (isWanted(MOSS_OPTION) && hasFamily({ "stone", "plaster", "wood", "metal" }))
	{
		options.push_back({ .name = std::string(MOSS_OPTION), .values = { "none", "some", "thick" } });
	}

	if (isWanted(PAINT_OPTION) && hasFamily({ "stone", "plaster", "wood", "metal" }))
	{
		options.push_back({ .name = std::string(PAINT_OPTION), .values = { "none" }, .family = "paint" });
	}
}

[[nodiscard]] bool ReadWithout(
	const std::string& in_path,
	const toml::table& in_file,
	std::vector<std::string>& out_without
)
{
	const toml::node* const node = in_file.get("without");

	if (node == nullptr)
	{
		return true;
	}

	if (ReadTexts(in_path, *node, "without", out_without) == false)
	{
		return false;
	}

	for (const std::string& name : out_without)
	{
		if (std::find(CONDITIONS.begin(), CONDITIONS.end(), name) == CONDITIONS.end())
		{
			SOLAR_LOG_ERR(
				CORE, "{}:{}: a block can be without wear, moss or paint, not {}", in_path, LineOf(*node), name
			);
			return false;
		}
	}

	return true;
}

// The options on one side of a limit, each with the values it is about.
[[nodiscard]] bool ReadLimitSide(
	const std::string& in_path,
	const toml::node& in_node,
	const world::BlockOptions& in_options,
	std::vector<world::BlockLimit::Values>& out_side
)
{
	const toml::table* const side = in_node.as_table();

	if (side == nullptr || side->empty())
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: this should be like {{ style = \"log\" }}", in_path, LineOf(in_node));
		return false;
	}

	for (const auto& [name, node] : *side)
	{
		const auto isNamed = [&name](const world::BlockOption& in_option)
		{
			return in_option.name == name.str();
		};

		const auto option = std::find_if(in_options.options.begin(), in_options.options.end(), isNamed);

		if (option == in_options.options.end())
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: there is no option called {}", in_path, LineOf(in_node), name.str());
			return false;
		}

		world::BlockLimit::Values& added = out_side.emplace_back();
		added.option = name.str();

		if (ReadTexts(in_path, node, name.str(), added.values) == false)
		{
			return false;
		}

		for (const std::string& value : added.values)
		{
			const bool isKnown = std::find(option->values.begin(), option->values.end(), value) != option->values.end();

			// A material may come from a package that is not there.
			if (isKnown == false && option->family.empty())
			{
				SOLAR_LOG_ERR(CORE, "{}:{}: {} cannot be {}", in_path, LineOf(node), name.str(), value);
				return false;
			}
		}
	}

	return true;
}

[[nodiscard]] bool ReadLimits(
	const std::string& in_path,
	const toml::table& in_file,
	world::BlockOptions& inout_options
)
{
	const toml::node* const node = in_file.get("limits");

	if (node == nullptr)
	{
		return true;
	}

	if (node->is_array() == false)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: limits should be a list", in_path, LineOf(*node));
		return false;
	}

	for (const toml::node& entry : *node->as_array())
	{
		const toml::table* const limit = entry.as_table();

		if (limit == nullptr || HasOnly(in_path, *limit, { "when", "only", "never" }) == false)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: a limit should have when, and only or never", in_path, LineOf(entry));
			return false;
		}

		const toml::node* const when = limit->get("when");
		const toml::node* const only = limit->get("only");
		const toml::node* const never = limit->get("never");

		if (when == nullptr || (only == nullptr) == (never == nullptr))
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: a limit should have when, and only or never", in_path, LineOf(entry));
			return false;
		}

		world::BlockLimit added;
		added.isOnly = only != nullptr;

		if (ReadLimitSide(in_path, *when, inout_options, added.when) == false ||
			ReadLimitSide(in_path, added.isOnly ? *only : *never, inout_options, added.what) == false)
		{
			return false;
		}

		inout_options.limits.push_back(std::move(added));
	}

	return true;
}
}

bool ReadBlockOptions(
	const std::string& in_path,
	std::string_view in_package,
	const toml::table& in_file,
	BlockReader& inout_reader,
	BlockFile& inout_block
)
{
	std::vector<std::string> without;

	if (ReadWithout(in_path, in_file, without) == false)
	{
		return false;
	}

	if (const toml::node* const node = in_file.get("options"); node != nullptr)
	{
		const toml::table* const options = node->as_table();

		if (options == nullptr)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: options should be written below [options]", in_path, LineOf(*node));
			return false;
		}

		for (const auto& [name, option] : *options)
		{
			if (ReadOption(in_path, in_package, in_file, name, option, inout_reader, inout_block) == false)
			{
				return false;
			}
		}
	}

	if (inout_block.drawingOption.empty() &&
		(inout_block.drawings.size() != 1 || inout_block.drawings.front().name != ONLY_DRAWINGS))
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: drawings should be one list called all, or an option should choose between them",
			in_path, LineOf(*in_file.get("drawings"))
		);
		return false;
	}

	AddConditions(without, inout_block);

	// An option of its own with one of these names needs the game's to be out of the way.
	for (const world::BlockOption& option : inout_block.options.options)
	{
		const auto isSame = [&option](const world::BlockOption& in_other)
		{
			return in_other.name == option.name;
		};

		if (std::count_if(inout_block.options.options.begin(), inout_block.options.options.end(), isSame) > 1)
		{
			SOLAR_LOG_ERR(CORE, "{}:1: {} comes with the game, so without should name it", in_path, option.name);
			return false;
		}
	}

	return ReadLimits(in_path, in_file, inout_block.options);
}
}
