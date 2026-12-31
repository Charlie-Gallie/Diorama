#pragma once

#include "solar/core/Error.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace solar::world
{
	class BlockTypes;
}

namespace solar
{
	// A folder of modules, assets and data. The game itself is one, and so is every mod.
	//
	// What it holds is written in text files, so that the server, the client and the tools all read the
	// same thing:
	//
	//   package.toml        what it is and which modules it has
	//   data/blocks.toml    its blocks, if it has any
	struct Package
	{
		// The folder's name, and what everything in it is named after, as in "base:stone"
		std::string name;

		std::string version;

		// With the package they are in, such as "base/player", in the order they start and tick
		std::vector<std::string> modules;

		// Which of them says what the terrain is, or empty if none does
		std::string generator;
	};

	// Reads the package called in_name and adds its blocks to inout_blockTypes. Whatever is wrong with it
	// is logged with the line it is on
	[[nodiscard]] Error LoadPackage(std::string_view in_name, world::BlockTypes& inout_blockTypes, Package& out_package);
}
