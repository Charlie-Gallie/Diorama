#pragma once

#include "solar/world/Block.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace solar::world
{
	// What a package says about one kind of block
	struct BlockDefinition
	{
		// With the package it comes from, such as "base:stone". This is what a block really is, and its
		// number only stands for it until the game closes
		std::string name;

		// Where its patterns are, up to the variant's number, such as "game/base/assets/blocks/stone"
		std::string patternPath;

		// How many patterns it has, one of which is picked for each block from where the block is
		int variants = 1;

		// Whether it stops whatever walks into it
		bool isSolid = true;
	};

	// Every kind of block there is this session, and the number each one has. All of a server's worlds
	// share one, so a number means the same block everywhere
	class BlockTypes
	{
	public:
		BlockTypes();

		BlockTypes(const BlockTypes&) = delete;
		BlockTypes& operator=(const BlockTypes&) = delete;

		// Gives a definition the next number. False if the name is taken or there are no numbers left
		[[nodiscard]] bool Add(BlockDefinition in_definition);

		// Air for a name nothing has added
		BlockType Find(std::string_view in_name) const;

		// Air's for a number nothing has
		const BlockDefinition& Get(BlockType in_type) const
		{
			return definitions[in_type.value < definitions.size() ? in_type.value : airBlock.value];
		}

		// How many there are with air, so every type's number is below this
		int GetCount() const { return static_cast<int>(definitions.size()); }

	private:
		// A type's number is its index here
		std::vector<BlockDefinition> definitions;
		std::unordered_map<std::string, BlockType> byName;
	};
}
