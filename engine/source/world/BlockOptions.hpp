#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

// One kind of block comes in many variations, such as base:wood[type=walnut,wear=worn].
// Each that something uses is a block type with a number of its own, made the first time it is asked for.
namespace solar::world
{
// What one option of a variation is set to.
struct BlockChoice
{
	std::string option;
	std::string value;

	bool operator==(const BlockChoice&) const = default;
};

// What can be chosen about a kind of block.
struct BlockOption
{
	std::string name;

	// The first is what it is unless something else is chosen.
	std::vector<std::string> values;

	// Every material of this family is a value too, whichever package it comes from. Empty if it takes none.
	std::string family;
};

// Rules combinations out. Where every option in when has one of the values there, each option in what
// has to have one of the values there, or none of them if it is not isOnly.
struct BlockLimit
{
	struct Values
	{
		std::string option;
		std::vector<std::string> values;
	};

	std::vector<Values> when;
	std::vector<Values> what;
	bool isOnly = true;
};

struct BlockOptions
{
	std::vector<BlockOption> options;
	std::vector<BlockLimit> limits;
};

// The family of every material there is, by its name with the package, such as base:oak.
using MaterialFamilies = std::map<std::string, std::string, std::less<>>;

// Takes a name apart into the kind, such as base:wood, and what is chosen.
// Returns false if it is not written as one.
[[nodiscard]] bool SplitBlockName(
	std::string_view in_name,
	std::string& out_kind,
	std::vector<BlockChoice>& out_choices
);

// The name a variation goes by everywhere, however it was asked for: the options in the order the kind has
// them, without those that are as they would be anyway.
// Returns false if there is no such variation, and out_reason says why.
[[nodiscard]] bool ResolveVariation(
	std::string_view in_kind,
	const BlockOptions& in_options,
	const MaterialFamilies& in_families,
	const std::vector<BlockChoice>& in_choices,
	std::string& out_name,
	std::string& out_reason
);
}
