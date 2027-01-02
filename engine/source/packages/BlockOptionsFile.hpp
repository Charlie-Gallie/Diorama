#pragma once

#include <string>
#include <string_view>

#include "packages/BlockFile.hpp"
#include "packages/TomlFile.hpp"

namespace solar
{
// Reads what can be chosen about a block, once its parts and drawings are there.
// Whatever is wrong with it is logged with the line it is on.
[[nodiscard]] bool ReadBlockOptions(
	const std::string& in_path,
	std::string_view in_package,
	const toml::table& in_file,
	BlockReader& inout_reader,
	BlockFile& inout_block
);
}
