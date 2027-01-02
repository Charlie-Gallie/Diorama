#include "packages/MaterialFile.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <optional>

#include "solar/core/Log.hpp"

namespace solar
{
namespace
{
constexpr std::string_view FAMILIES[] = {
	"ground", "stone", "plaster", "wood", "metal", "plant", "cloth", "glass", "paint"
};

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
}

bool IsFamily(std::string_view in_name)
{
	return std::find(std::begin(FAMILIES), std::end(FAMILIES), in_name) != std::end(FAMILIES);
}

bool ReadColors(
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

bool ReadMaterial(const std::string& in_path, Material& out_material)
{
	toml::table file;

	if (ReadToml(in_path, file) != Error::NONE ||
		HasOnly(in_path, file, { "family", "colors" }) == false ||
		ReadValue(in_path, file, "family", "text", out_material.family) == false)
	{
		return false;
	}

	if (IsFamily(out_material.family) == false)
	{
		const toml::node* const node = file.get("family");
		const uint32_t line = node != nullptr ? node->source().begin.line : 1;

		SOLAR_LOG_ERR(CORE, "{}:{}: there is no family called \"{}\"", in_path, line, out_material.family);
		return false;
	}

	const toml::node* const colors = file.get("colors");

	if (colors == nullptr)
	{
		SOLAR_LOG_ERR(CORE, "{}:1: it has no colors", in_path);
		return false;
	}

	return ReadColors(in_path, *colors, out_material.colors);
}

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
}
