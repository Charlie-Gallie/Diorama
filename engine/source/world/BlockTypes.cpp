#include "world/BlockTypes.hpp"

#include <cstdint>
#include <utility>
#include <vector>

#include "solar/core/Log.hpp"

namespace solar::world
{
BlockTypes::BlockTypes()
{
	(void)AddLocked({ .name = "air", .isSolid = false });
}

bool BlockTypes::Add(BlockDefinition in_definition)
{
	const std::scoped_lock lock(mutex);

	return AddLocked(std::move(in_definition));
}

bool BlockTypes::AddLocked(BlockDefinition in_definition)
{
	const auto number = static_cast<size_t>(GetCount());

	if (byName.contains(in_definition.name))
	{
		SOLAR_LOG_ERR(WORLD, "There is already a block called {}", in_definition.name);
		return false;
	}

	if (number >= MOST_TYPES)
	{
		SOLAR_LOG_ERR(WORLD, "No number left for the block {}, every one of {} is taken", in_definition.name, number);
		return false;
	}

	std::unique_ptr<Page>& page = pages[number / PAGE_SIZE];

	if (page == nullptr)
	{
		page = std::make_unique<Page>();
	}

	byName.emplace(in_definition.name, BlockType{ static_cast<uint16_t>(number) });
	(*page)[number % PAGE_SIZE] = std::move(in_definition);
	count.store(static_cast<int>(number) + 1, std::memory_order_release);

	return true;
}

void BlockTypes::AddMaterial(std::string_view in_name, std::string_view in_family)
{
	const std::scoped_lock lock(mutex);

	families.insert_or_assign(std::string(in_name), std::string(in_family));
}

BlockType BlockTypes::FindOrMake(std::string_view in_name)
{
	const std::scoped_lock lock(mutex);

	if (const auto known = byName.find(std::string(in_name)); known != byName.end())
	{
		return known->second;
	}

	std::string kindName;
	std::vector<BlockChoice> choices;

	if (SplitBlockName(in_name, kindName, choices) == false)
	{
		SOLAR_LOG_WARN(WORLD, "{} should be written like base:wood[type=oak,wear=worn]", in_name);
		return airBlock;
	}

	const auto kind = byName.find(kindName);

	if (kind == byName.end())
	{
		return airBlock;
	}

	if (choices.empty())
	{
		return kind->second;
	}

	const BlockDefinition& definition = Get(kind->second);

	if (definition.options == nullptr)
	{
		SOLAR_LOG_WARN(WORLD, "{} has no options", kindName);
		return airBlock;
	}

	std::string name;
	std::string reason;

	if (ResolveVariation(kindName, *definition.options, families, choices, name, reason) == false)
	{
		SOLAR_LOG_WARN(WORLD, "{}", reason);
		return airBlock;
	}

	// It may have been asked for before, written another way.
	if (const auto known = byName.find(name); known != byName.end())
	{
		return known->second;
	}

	if (AddLocked({ .name = name, .isSolid = definition.isSolid }) == false)
	{
		return airBlock;
	}

	return byName.at(name);
}

bool BlockTypes::FindOrKeep(const std::string& in_name, BlockType& out_type)
{
	out_type = FindOrMake(in_name);

	if (out_type != airBlock || in_name == Get(airBlock).name)
	{
		return true;
	}

	SOLAR_LOG_WARN(WORLD, "The world has {}, which this game does not. Something else stands in for it", in_name);

	const std::scoped_lock lock(mutex);

	if (AddLocked({ .name = in_name, .isMissing = true }) == false)
	{
		return false;
	}

	out_type = byName.at(in_name);

	return true;
}

bool BlockTypes::Has(BlockEntry in_entry) const
{
	const BlockType type = BlockTypeOf(in_entry);
	const uint32_t orientation = BlockOrientationOf(in_entry);

	// Made again from its parts, as nothing may be left in the bits that mean nothing yet.
	return type.value < GetCount() && orientation < blockOrientationCount &&
		in_entry == MakeBlock(type, orientation);
}
}
