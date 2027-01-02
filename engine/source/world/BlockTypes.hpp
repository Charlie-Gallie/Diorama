#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include "solar/world/Block.hpp"
#include "world/BlockOptions.hpp"

namespace solar::world
{
// What the game has to know about a block, besides what it looks like.
struct BlockDefinition
{
	// With the package it comes from, such as "base:stone", and what is chosen if it is a variation.
	// This is what a block really is, and its number only stands for it until the game closes.
	std::string name;

	// Whether it stops whatever walks into it.
	bool isSolid = true;

	// Whether it only keeps the place of a block that a saved world has and this game does not.
	bool isMissing = false;

	// What can be chosen about it. Null if nothing can, and for a variation, as it has been chosen already.
	std::shared_ptr<const BlockOptions> options;
};

// Every kind of block there is this session and every variation in use, and the number each one has.
// All of a server's worlds share one, so a number means the same block everywhere.
//
// More are added while the game runs, and anything may be asked from any thread meanwhile, as terrain is
// generated on several.
class BlockTypes
{
public:
	BlockTypes();

	BlockTypes(const BlockTypes&) = delete;
	BlockTypes& operator=(const BlockTypes&) = delete;

	// Gives a definition the next number. False if the name is taken or there are no numbers left.
	[[nodiscard]] bool Add(BlockDefinition in_definition);

	// Lets every option that takes the family have the material. in_name has the package it is in.
	void AddMaterial(std::string_view in_name, std::string_view in_family);

	// Makes a variation that nothing has asked for yet.
	// Air for a name there is no block for, and the reason is logged if it is a variation that cannot be.
	BlockType FindOrMake(std::string_view in_name);

	// The same for a name from a saved world. One that is no block any more keeps its name and gets a
	// number, so that nothing is lost if it comes back. False if there are no numbers left.
	[[nodiscard]] bool FindOrKeep(const std::string& in_name, BlockType& out_type);

	// Air's for a number nothing has.
	const BlockDefinition& Get(BlockType in_type) const
	{
		const size_t number = in_type.value < GetCount() ? in_type.value : airBlock.value;

		return (*pages[number / PAGE_SIZE])[number % PAGE_SIZE];
	}

	// Whether there is such a block. Anything that comes from a module or over the network may not be one.
	bool Has(BlockEntry in_entry) const;

	// How many there are with air, so every type's number is below this.
	int GetCount() const
	{
		return count.load(std::memory_order_acquire);
	}

private:
	static constexpr size_t PAGE_SIZE = 256;
	static constexpr size_t MOST_TYPES = size_t{ std::numeric_limits<uint16_t>::max() } + 1;

	using Page = std::array<BlockDefinition, PAGE_SIZE>;

	[[nodiscard]] bool AddLocked(BlockDefinition in_definition);

	// A type's number is its place in these.
	// In pages, so that a definition never moves and can be read while another is added.
	std::array<std::unique_ptr<Page>, MOST_TYPES / PAGE_SIZE> pages;

	// Raised only once the definition is in place.
	std::atomic<int> count = 0;

	// Guards what is below, and adding.
	std::mutex mutex;
	std::unordered_map<std::string, BlockType> byName;
	MaterialFamilies families;
};
}
