#pragma once

#include <string>
#include <string_view>

namespace solar
{
// Where a package keeps one kind of its files, such as "game/base/assets/blocks".
std::string AssetFolderOf(std::string_view in_package, std::string_view in_folder);

// Where the file of something with a package in its name is, such as "base:stone".
// Empty for a name that no file could have.
std::string AssetPathOf(std::string_view in_name, std::string_view in_folder, std::string_view in_extension);
}
