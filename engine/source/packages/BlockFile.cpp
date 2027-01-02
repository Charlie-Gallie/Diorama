#include "packages/BlockFile.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <optional>
#include <set>
#include <utility>

#include "core/PlainName.hpp"
#include "packages/TomlFile.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "world/BlockTypes.hpp"

namespace solar
{
namespace
{
constexpr std::string_view BLOCK_FOLDER = "blocks";
constexpr std::string_view MATERIAL_FOLDER = "materials";

constexpr char AIR_LETTER = '.';

// These would end or escape the text that the letters are written in.
constexpr std::string_view RESERVED_LETTERS = ".'\"\\";

// The kinds of material there are, for whatever works on all materials of a kind.
constexpr std::string_view FAMILIES[] = { "ground", "stone", "wood", "metal", "plant", "cloth", "glass" };

using Materials = std::map<std::string, std::vector<FileColor>, std::less<>>;

// The number each letter stands for, and 0 for a letter that stands for nothing.
using Letters = std::array<uint8_t, 256>;

// What is needed to say where something is wrong.
struct Source
{
	// Of the file being read.
	std::string path;

	// The package it is in, which is where a name without one is looked for.
	std::string_view package;
};

// Where a package keeps one kind of its files, such as "game/base/assets/blocks".
std::string FolderOf(std::string_view in_package, std::string_view in_folder)
{
	std::string path = "game/";
	path.append(in_package).append("/assets/").append(in_folder);

	return path;
}

// Empty for a name that no file could have.
std::string PathOf(std::string_view in_name, std::string_view in_folder, std::string_view in_extension)
{
	const size_t middle = in_name.find(':');

	if (middle == std::string_view::npos)
	{
		return {};
	}

	const std::string_view package = in_name.substr(0, middle);
	const std::string_view name = in_name.substr(middle + 1);

	if (IsPlainName(package) == false || IsPlainName(name) == false)
	{
		return {};
	}

	std::string path = FolderOf(package, in_folder);
	path.append("/").append(name).append(in_extension);

	return path;
}

bool IsLetter(char in_letter)
{
	return in_letter > ' ' && in_letter <= '~' && RESERVED_LETTERS.find(in_letter) == std::string_view::npos;
}

std::optional<FileColor> ParseColor(std::string_view in_text)
{
	constexpr size_t LENGTH = 7;
	constexpr int HEXADECIMAL = 16;

	uint32_t value = 0;

	if (in_text.size() != LENGTH || in_text.front() != '#')
	{
		return std::nullopt;
	}

	const char* const end = in_text.data() + in_text.size();
	const std::from_chars_result result = std::from_chars(in_text.data() + 1, end, value, HEXADECIMAL);

	if (result.ec != std::errc() || result.ptr != end)
	{
		return std::nullopt;
	}

	return FileColor{
		.red = static_cast<uint8_t>(value >> 16),
		.green = static_cast<uint8_t>(value >> 8),
		.blue = static_cast<uint8_t>(value),
	};
}

[[nodiscard]] bool ReadColors(
	const std::string& in_path,
	const toml::node& in_node,
	std::vector<FileColor>& out_colors
)
{
	const toml::array* const list = in_node.as_array();

	if (list == nullptr || list->empty())
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: colors should be a list of colors", in_path, in_node.source().begin.line);
		return false;
	}

	for (const toml::node& node : *list)
	{
		const std::optional<FileColor> color = ParseColor(node.value_exact<std::string_view>().value_or(""));

		if (color.has_value() == false)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: a color should be like \"#6c924a\"", in_path, node.source().begin.line);
			return false;
		}

		out_colors.push_back(*color);
	}

	return true;
}

[[nodiscard]] bool ReadMaterial(const std::string& in_path, std::vector<FileColor>& out_colors)
{
	toml::table file;
	std::string family;

	if (ReadToml(in_path, file) != Error::NONE ||
		HasOnly(in_path, file, { "family", "colors" }) == false ||
		ReadValue(in_path, file, "family", "text", family) == false)
	{
		return false;
	}

	if (std::find(std::begin(FAMILIES), std::end(FAMILIES), family) == std::end(FAMILIES))
	{
		const toml::node* const node = file.get("family");
		const uint32_t line = node != nullptr ? node->source().begin.line : 1;

		SOLAR_LOG_ERR(CORE, "{}:{}: there is no family called \"{}\"", in_path, line, family);
		return false;
	}

	const toml::node* const colors = file.get("colors");

	if (colors == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:1: it has no colors", in_path);
		return false;
	}

	return ReadColors(in_path, *colors, out_colors);
}

// The colors of a material, or null if it could not be read.
const std::vector<FileColor>* FindMaterial(
	const Source& in_source,
	const toml::node& in_node,
	Materials& inout_materials
)
{
	std::string name = in_node.value_exact<std::string>().value_or("");

	if (name.find(':') == std::string::npos)
	{
		name = std::string(in_source.package) + ":" + name;
	}

	if (const auto known = inout_materials.find(name); known != inout_materials.end())
	{
		return &known->second;
	}

	const std::string path = PathOf(name, MATERIAL_FOLDER, MATERIAL_EXTENSION);
	std::vector<FileColor> colors;

	if (path.empty() || ReadMaterial(path, colors) == false)
	{
		const uint32_t line = in_node.source().begin.line;

		SOLAR_LOG_ERR(CORE, "{}:{}: there is no usable material called \"{}\"", in_source.path, line, name);
		return nullptr;
	}

	return &inout_materials.emplace(std::move(name), std::move(colors)).first->second;
}

// The color of a shade, the first being the first color and the last the last.
FileColor BlendShade(const std::vector<FileColor>& in_colors, size_t in_shade, size_t in_shadeCount)
{
	const size_t steps = std::max<size_t>(in_shadeCount - 1, 1);

	// Whole numbers, so that a shade that falls on a color is exactly that color.
	const size_t place = in_shade * (in_colors.size() - 1);
	const FileColor& before = in_colors[place / steps];
	const FileColor& after = in_colors[std::min(place / steps + 1, in_colors.size() - 1)];
	const double amount = static_cast<double>(place % steps) / static_cast<double>(steps);

	const auto blend = [amount](uint8_t in_before, uint8_t in_after)
	{
		return static_cast<uint8_t>(std::lround(in_before + (in_after - in_before) * amount));
	};

	return {
		.red = blend(before.red, after.red),
		.green = blend(before.green, after.green),
		.blue = blend(before.blue, after.blue),
	};
}

[[nodiscard]] bool AddShades(
	const Source& in_source,
	const toml::node& in_node,
	const std::vector<FileColor>& in_partColors,
	std::vector<FileColor>& inout_colors,
	Letters& inout_letters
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

		if (IsLetter(letter) == false)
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

		// There are fewer letters than this can count.
		number = static_cast<uint8_t>(inout_colors.size());
		inout_colors.push_back(BlendShade(in_partColors, shade, shades.size()));
	}

	return true;
}

[[nodiscard]] bool ReadPart(
	const Source& in_source,
	const toml::node& in_node,
	Materials& inout_materials,
	std::vector<FileColor>& inout_colors,
	Letters& inout_letters
)
{
	const toml::table* const part = in_node.as_table();
	const uint32_t line = in_node.source().begin.line;

	if (part == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:{}: a part should have a material and shades", in_source.path, line);
		return false;
	}

	if (HasOnly(in_source.path, *part, { "material", "colors", "shades" }) == false)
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

	if (material != nullptr)
	{
		const std::vector<FileColor>* const found = FindMaterial(in_source, *material, inout_materials);

		return found != nullptr && AddShades(in_source, *shades, *found, inout_colors, inout_letters);
	}

	std::vector<FileColor> ownColors;

	return ReadColors(in_source.path, *colors, ownColors) &&
		AddShades(in_source, *shades, ownColors, inout_colors, inout_letters);
}

// Reads one line of a drawing, which is a row of every layer.
[[nodiscard]] bool ReadRow(
	const std::string& in_path,
	uint32_t in_line,
	std::string_view in_row,
	const Letters& in_letters,
	int in_z,
	BlockDrawing& inout_drawing
)
{
	constexpr size_t SIZE = world::blockVoxels;

	// The letters of each layer, and the space after it.
	constexpr size_t STRIDE = SIZE + 1;
	constexpr size_t LENGTH = SIZE * STRIDE - 1;

	if (in_row.size() != LENGTH)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: a line of a drawing should be {} groups of {} letters, {} characters in all, and this has {}",
			in_path, in_line, SIZE, SIZE, LENGTH, in_row.size()
		);
		return false;
	}

	for (size_t place = 0; place < LENGTH; ++place)
	{
		const char letter = in_row[place];
		const size_t x = place % STRIDE;
		const size_t y = place / STRIDE;

		if (x == SIZE)
		{
			if (letter != ' ')
			{
				SOLAR_LOG_ERR(CORE, "{}:{}: character {} should be a space", in_path, in_line, place + 1);
				return false;
			}

			continue;
		}

		const uint8_t number = in_letters[static_cast<uint8_t>(letter)];

		if (number == 0 && letter != AIR_LETTER)
		{
			SOLAR_LOG_ERR(CORE, "{}:{}: no part has the letter at character {}", in_path, in_line, place + 1);
			return false;
		}

		inout_drawing[(static_cast<size_t>(in_z) * SIZE + y) * SIZE + x] = number;
	}

	return true;
}

[[nodiscard]] bool ReadDrawing(
	const std::string& in_path,
	const toml::node& in_node,
	const Letters& in_letters,
	BlockDrawing& out_drawing
)
{
	const std::string text = in_node.value_exact<std::string>().value_or("");
	const toml::source_region& source = in_node.source();

	// The line break after the opening quotes is not part of the text, so the lines are counted from the end.
	const auto breaks = static_cast<uint32_t>(std::count(text.begin(), text.end(), '\n'));
	uint32_t line = source.end.line - std::min(breaks, source.end.line);

	std::string_view rest = text;
	int row = 0;

	while (rest.empty() == false)
	{
		const size_t end = std::min(rest.find('\n'), rest.size());
		std::string_view content = rest.substr(0, end);

		if (content.ends_with('\r'))
		{
			content.remove_suffix(1);
		}

		if (row < world::blockVoxels && ReadRow(in_path, line, content, in_letters, row, out_drawing) == false)
		{
			return false;
		}

		rest.remove_prefix(std::min(end + 1, rest.size()));
		++row;
		++line;
	}

	if (row != world::blockVoxels)
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: a drawing should be text of {} lines, and this has {}",
			in_path, source.begin.line, world::blockVoxels, row
		);
		return false;
	}

	return true;
}

[[nodiscard]] bool ReadDrawings(
	const std::string& in_path,
	const toml::table& in_drawings,
	const Letters& in_letters,
	std::vector<BlockDrawing>& out_drawings
)
{
	if (HasOnly(in_path, in_drawings, { "all" }) == false)
	{
		return false;
	}

	const toml::array* const list = in_drawings["all"].as_array();

	if (list == nullptr || list->empty() || list->size() > static_cast<size_t>(world::mostBlockVariants))
	{
		SOLAR_LOG_ERR(
			CORE, "{}:{}: drawings should have a list called all, of 1 to {} drawings",
			in_path, in_drawings.source().begin.line, world::mostBlockVariants
		);
		return false;
	}

	out_drawings.resize(list->size());

	for (size_t index = 0; index < list->size(); ++index)
	{
		if (ReadDrawing(in_path, (*list)[index], in_letters, out_drawings[index]) == false)
		{
			return false;
		}
	}

	return true;
}
}

Error BlockReader::Read(std::string_view in_name, BlockFile& out_block)
{
	out_block = {};

	const std::string path = PathOf(in_name, BLOCK_FOLDER, BLOCK_EXTENSION);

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

	if (HasOnly(path, file, { "solid", "random_turn", "parts", "drawings" }) == false ||
		ReadValue(path, file, "solid", "true or false", out_block.isSolid) == false ||
		ReadValue(path, file, "random_turn", "true or false", out_block.hasRandomTurn) == false)
	{
		return Error::INVALID_DATA;
	}

	const toml::table* const parts = file["parts"].as_table();
	const toml::table* const drawings = file["drawings"].as_table();

	if (parts == nullptr || drawings == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:1: a block needs [parts] and [drawings]", path);
		return Error::INVALID_DATA;
	}

	const Source source{ .path = path, .package = in_name.substr(0, in_name.find(':')) };
	Letters letters{};

	out_block.colors.push_back({});

	for (const auto& [name, part] : *parts)
	{
		if (ReadPart(source, part, materials, out_block.colors, letters) == false)
		{
			return Error::INVALID_DATA;
		}
	}

	return ReadDrawings(path, *drawings, letters, out_block.drawings) ? Error::NONE : Error::INVALID_DATA;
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
			const std::string path = FolderOf(package, folder);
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
