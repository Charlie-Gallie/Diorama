#include "world/BlockTypes.hpp"

#include "core/PlainName.hpp"
#include "solar/core/Log.hpp"

#include <limits>
#include <utility>

namespace solar::world
{
	std::string PatternPathOf(std::string_view in_name)
	{
		const size_t middle = in_name.find(':');

		if (middle == std::string_view::npos || IsPlainName(in_name.substr(0, middle)) == false || IsPlainName(in_name.substr(middle + 1)) == false)
		{
			return {};
		}

		return "game/" + std::string(in_name.substr(0, middle)) + "/assets/blocks/" + std::string(in_name.substr(middle + 1));
	}

	BlockTypes::BlockTypes()
	{
		definitions.push_back({ .name = "air", .variants = 0, .isSolid = false });
		byName.emplace("air", airBlock);
	}

	bool BlockTypes::Add(BlockDefinition in_definition)
	{
		if (byName.contains(in_definition.name))
		{
			SOLAR_LOG_ERR(WORLD, "There is already a block called {}", in_definition.name);
			return false;
		}

		if (definitions.size() > std::numeric_limits<uint16_t>::max())
		{
			SOLAR_LOG_ERR(WORLD, "No number left for the block {}, every one of {} is taken", in_definition.name, definitions.size());
			return false;
		}

		byName.emplace(in_definition.name, BlockType{ static_cast<uint16_t>(definitions.size()) });
		definitions.push_back(std::move(in_definition));

		return true;
	}

	BlockType BlockTypes::Find(std::string_view in_name) const
	{
		const auto found = byName.find(std::string(in_name));

		return found != byName.end() ? found->second : airBlock;
	}

	bool BlockTypes::Has(BlockEntry in_entry) const
	{
		const BlockType type = BlockTypeOf(in_entry);
		const uint32_t orientation = BlockOrientationOf(in_entry);

		// Made again from its parts, as nothing may be left in the bits that mean nothing yet
		return type.value < definitions.size() && orientation < blockOrientationCount && in_entry == MakeBlock(type, orientation);
	}
}
