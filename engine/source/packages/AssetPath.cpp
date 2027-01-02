#include "packages/AssetPath.hpp"

#include <cstddef>

#include "core/PlainName.hpp"

namespace solar
{
std::string AssetFolderOf(std::string_view in_package, std::string_view in_folder)
{
	std::string path = "game/";
	path.append(in_package).append("/assets/").append(in_folder);

	return path;
}

std::string AssetPathOf(std::string_view in_name, std::string_view in_folder, std::string_view in_extension)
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

	std::string path = AssetFolderOf(package, in_folder);
	path.append("/").append(name).append(in_extension);

	return path;
}
}
