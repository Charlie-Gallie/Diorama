#include "packages/BlockFile.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

#include "core/PlainName.hpp"
#include "packages/AssetPath.hpp"
#include "packages/BlockOptionsFile.hpp"
#include "packages/DrawingFile.hpp"
#include "packages/MaterialFile.hpp"
#include "packages/TomlFile.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "world/BlockTypes.hpp"

namespace solar
{
namespace
{
// What is needed to read one file.
struct Source
{
	std::string path;

	// The package it is in, which is where a name without one is looked for.
	std::string_view package;

	BlockReader& reader;
};

[[nodiscard]] bool AddShades(
	const Source& in_source,
	const toml::node& in_node,
	BlockFile& inout_block,
	DrawingLetters& inout_letters
)
{
	const std::string shades = in_node.value_exact<std::string>().value_or("");
	const uint32_t line = in_node.source().begin.line;

	if (shades.empty())
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: shades should be a letter for each shade", in_source.path, line);
		return false;
	}

	for (size_t shade = 0; shade < shades.size(); ++shade)
	{
		const char letter = shades[shade];

		if (IsDrawingLetter(letter) == false)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: shade {} cannot be used as a letter", in_source.path, line, shade + 1);
			return false;
		}

		uint8_t& number = inout_letters[static_cast<uint8_t>(letter)];

		if (number != 0)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: the letter {} is used twice", in_source.path, line, letter);
			return false;
		}

		// There are fewer letters than these can count.
		number = static_cast<uint8_t>(inout_block.shades.size());
		inout_block.shades.push_back({
			.part = static_cast<uint8_t>(inout_block.parts.size() - 1),
			.step = static_cast<uint8_t>(shade),
		});
	}

	inout_block.parts.back().shadeCount = shades.size();

	return true;
}

[[nodiscard]] bool ReadPart(
	const Source& in_source,
	std::string_view in_name,
	const toml::node& in_node,
	BlockFile& inout_block,
	DrawingLetters& inout_letters
)
{
	const toml::table* const part = in_node.as_table();
	const uint32_t line = in_node.source().begin.line;

	if (part == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: a part should have a material and shades", in_source.path, line);
		return false;
	}

	if (HasOnly(in_source.path, *part, { "material", "colors", "shades", "under" }) == false)
	{
		return false;
	}

	const toml::node* const material = part->get("material");
	const toml::node* const colors = part->get("colors");
	const toml::node* const shades = part->get("shades");

	if (shades == nullptr || (material == nullptr) == (colors == nullptr))
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: a part needs shades, and a material or colors", in_source.path, line);
		return false;
	}

	BlockPart& added = inout_block.parts.emplace_back();
	added.name = in_name;

	if (material != nullptr)
	{
		const std::string name = material->value_exact<std::string>().value_or("");
		const Material* const found = in_source.reader.FindMaterial(name, in_source.package);

		if (found == nullptr)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: there is no usable material called \"{}\"", in_source.path, line, name);
			return false;
		}

		added.material = *found;
	}
	else if (ReadColors(in_source.path, *colors, added.material.colors) == false)
	{
		return false;
	}

	return AddShades(in_source, *shades, inout_block, inout_letters);
}

// Once every part is there, as one can name another that comes after it.
[[nodiscard]] bool ReadUnder(const std::string& in_path, const toml::table& in_parts, BlockFile& inout_block)
{
	for (BlockPart& part : inout_block.parts)
	{
		const toml::node* const node = in_parts[part.name]["under"].node();

		if (node == nullptr)
		{
			continue;
		}

		const std::string name = node->value_exact<std::string>().value_or("");
		const auto isNamed = [&name](const BlockPart& in_part)
		{
			return in_part.name == name;
		};

		const auto found = std::find_if(inout_block.parts.begin(), inout_block.parts.end(), isNamed);

		if (found == inout_block.parts.end() || &*found == &part)
		{
			const uint32_t line = node->source().begin.line;

			SOLAR_LOG_ERR(CORE, "{}:{}: under should be the name of another part", in_path, line);
			return false;
		}

		part.under = static_cast<int>(found - inout_block.parts.begin());
	}

	return true;
}

[[nodiscard]] bool ReadDrawingSet(
	const std::string& in_path,
	const toml::key& in_name,
	const toml::node& in_node,
	const DrawingLetters& in_letters,
	DrawingSet& out_set
)
{
	constexpr size_t MOST_DRAWINGS = 256;

	const toml::array* const list = in_node.as_array();
	const uint32_t line = in_name.source().begin.line;

	if (IsPlainName(in_name.str()) == false)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: drawings should be named with a to z, 0 to 9 and _ only", in_path, line);
		return false;
	}

	if (list == nullptr || list->empty() || list->size() > MOST_DRAWINGS)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: {} should be a list of 1 to {} drawings", in_path, line, in_name.str(), MOST_DRAWINGS
		);
		return false;
	}

	out_set.name = in_name.str();
	out_set.drawings.resize(list->size());

	for (size_t index = 0; index < list->size(); ++index)
	{
		if (ReadDrawing(in_path, (*list)[index], in_letters, out_set.drawings[index]) == false)
		{
			return false;
		}
	}

	return true;
}

[[nodiscard]] bool ReadParts(
	const Source& in_source,
	const toml::table& in_parts,
	BlockFile& inout_block,
	DrawingLetters& out_letters
)
{
	// Air.
	inout_block.shades.push_back({});

	for (const auto& [name, part] : in_parts)
	{
		if (ReadPart(in_source, name.str(), part, inout_block, out_letters) == false)
		{
			return false;
		}
	}

	return ReadUnder(in_source.path, in_parts, inout_block);
}
}

const Material* BlockReader::FindMaterial(std::string_view in_name, std::string_view in_package)
{
	const bool hasPackage = in_name.find(':') != std::string_view::npos;
	const std::string name = hasPackage ? std::string(in_name) : std::string(in_package) + ":" + std::string(in_name);

	if (const auto known = materials.find(name); known != materials.end())
	{
		return &known->second;
	}

	const std::string path = AssetPathOf(name, MATERIAL_FOLDER, MATERIAL_EXTENSION);
	Material material;

	if (path.empty() || ReadMaterial(path, material) == false)
	{
		return nullptr;
	}

	return &materials.emplace(name, std::move(material)).first->second;
}

Error BlockReader::Read(std::string_view in_name, BlockFile& out_block)
{
	out_block = {};

	const std::string path = AssetPathOf(in_name, BLOCK_FOLDER, BLOCK_EXTENSION);

	if (path.empty())
	{
		SOLAR_LOG_ERR(CORE, "A block cannot be called {}", in_name);
		return Error::INVALID_DATA;
	}

	toml::table file;

	if (const Error error = ReadToml(path, file); error != Error::NONE)
	{
		return error;
	}

	const std::initializer_list<std::string_view> known = {
		"solid", "random_turn", "without", "limits", "parts", "options", "drawings"
	};

	if (HasOnly(path, file, known) == false ||
		ReadValue(path, file, "solid", "true or false", out_block.isSolid) == false ||
		ReadValue(path, file, "random_turn", "true or false", out_block.hasRandomTurn) == false)
	{
		return Error::INVALID_DATA;
	}

	const toml::table* const parts = file["parts"].as_table();
	const toml::table* const drawings = file["drawings"].as_table();

	if (parts == nullptr || parts->empty() || drawings == nullptr || drawings->empty())
	{
		SOLAR_LOG_ERR(CORE, "{}:1: a block needs [parts] and [drawings]", path);
		return Error::INVALID_DATA;
	}

	const Source source{ .path = path, .package = in_name.substr(0, in_name.find(':')), .reader = *this };
	DrawingLetters letters{};

	if (ReadParts(source, *parts, out_block, letters) == false)
	{
		return Error::INVALID_DATA;
	}

	for (const auto& [name, list] : *drawings)
	{
		if (ReadDrawingSet(path, name, list, letters, out_block.drawings.emplace_back()) == false)
		{
			return Error::INVALID_DATA;
		}
	}

	return ReadBlockOptions(path, source.package, file, *this, out_block) ? Error::NONE : Error::INVALID_DATA;
}

Error GetBlockFilesTime(const world::BlockTypes& in_blockTypes, int64_t& out_time)
{
	std::set<std::string_view> packages;

	for (int type = world::airBlock.value + 1; type < in_blockTypes.GetCount(); ++type)
	{
		const std::string_view name = in_blockTypes.Get({ static_cast<uint16_t>(type) }).name;
		packages.insert(name.substr(0, name.find(':')));
	}

	out_time = 0;

	for (const std::string_view package : packages)
	{
		for (const std::string_view folder : { BLOCK_FOLDER, MATERIAL_FOLDER })
		{
			const std::string path = AssetFolderOf(package, folder);
			int64_t modified = 0;

			// A package need not have materials of its own.
			if (filesystem::GetNewestModifiedTime(path.c_str(), modified) == Error::NONE)
			{
				out_time = std::max(out_time, modified);
			}
		}
	}

	return out_time != 0 ? Error::NONE : Error::FILESYSTEM_FAILURE;
}
}
