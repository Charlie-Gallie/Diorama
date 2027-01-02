#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "packages/Material.hpp"
#include "packages/TomlFile.hpp"

namespace solar
{
// The name is still to be chosen, and is only ever used from here.
inline constexpr std::string_view MATERIAL_EXTENSION = ".material";
inline constexpr std::string_view MATERIAL_FOLDER = "materials";

// A material's file says the family it belongs to and its colors:
//
//   family = "wood"
//   colors = ["#4a3322", "#bd976a"]    from dark to light, blended between
//
// Whatever is wrong with it is logged with the line it is on.
[[nodiscard]] bool ReadMaterial(const std::string& in_path, Material& out_material);

[[nodiscard]] bool ReadColors(
	const std::string& in_path,
	const toml::node& in_node,
	std::vector<FileColor>& out_colors
);
}
