#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "packages/BlockDrawing.hpp"
#include "packages/Material.hpp"
#include "solar/core/Error.hpp"
#include "world/BlockOptions.hpp"

namespace solar::world
{
class BlockTypes;
}

namespace solar
{
// The name is still to be chosen, and is only ever used from here.
inline constexpr std::string_view BLOCK_EXTENSION = ".block";
inline constexpr std::string_view BLOCK_FOLDER = "blocks";

// The options that no file has to mention, as their look is worked out from the material.
// A block has the ones that its materials can show, unless its file says it goes without.
inline constexpr std::string_view WEAR_OPTION = "wear";
inline constexpr std::string_view MOSS_OPTION = "moss";
inline constexpr std::string_view PAINT_OPTION = "paint";

// Some of a block's voxels, which are all made of one thing.
struct BlockPart
{
	std::string name;

	// Has no family if the part has colors of its own.
	Material material;

	// How many shades it is drawn with, from the darkest.
	size_t shadeCount = 0;

	// The part that shows where this one has worn through, or -1.
	// It is shaded as it is drawn a voxel further in, if it is there.
	int under = -1;
};

// One shade of one part.
struct BlockShade
{
	uint8_t part = 0;
	uint8_t step = 0;
};

// An option that decides what some of the parts are made of.
struct PartOption
{
	std::string name;
	std::vector<size_t> parts;

	// What each of the parts is made of, for each value. Empty if it takes a family, as then the value is the material.
	std::map<std::string, std::vector<std::string>, std::less<>> materials;
};

// Drawings that are all of the same thing. Which of them a block has comes from where it is.
struct DrawingSet
{
	std::string name;
	std::vector<BlockDrawing> drawings;
};

// What one file says about one block:
//
//   solid = true           whether it stops whoever walks into it, true if left out
//   random_turn = false    whether each is turned some way that comes from where it is, false if left out
//   without = ["paint"]    which of wear, moss and paint it does not take
//   limits = [ ... ]       which choices do not go together
//
//   [parts]                the letters that stand for its voxels, from dark to light
//   bark = { material = "oak", shades = "abcd", under = "core" }
//   core = { material = "ash", shades = "ABCD" }
//   glow = { colors = ["#f0b050", "#ffe8a0"], shades = "01" }
//
//   [options]              what can be chosen
//   type = { part = "bark", family = "wood" }
//   heat = { part = ["bark", "core"], materials = { cold = ["oak", "ash"], hot = ["coal", "ember"] } }
//   style = { drawings = ["planks", "log"] }
//
//   [drawings]             a list for each style, or one called all
//   planks = ['''...''', '''...''']
//   log = ['''...''']
//
// A limit is { when = { style = "log" }, only = { type = ["oak", "walnut"] } }, or never in place of only.
//
// Its name is the name of the file. Materials have a file each, since many blocks share them.
struct BlockFile
{
	bool isSolid = true;
	bool hasRandomTurn = false;

	std::vector<BlockPart> parts;

	// What a drawing's numbers mean. The first stands for air.
	std::vector<BlockShade> shades;

	std::vector<DrawingSet> drawings;

	// The options that decide the material of a part, and the one that decides the drawings, if any.
	std::vector<PartOption> partOptions;
	std::string drawingOption;

	// Everything that can be chosen, with wear, moss and paint.
	world::BlockOptions options;
};

// Reads the files of blocks, and keeps the materials they share so that each is read once.
class BlockReader
{
public:
	// in_name has the package it is in, such as "base:stone", and nothing chosen.
	// Whatever is wrong with the file is logged with the line it is on.
	[[nodiscard]] Error Read(std::string_view in_name, BlockFile& out_block);

	// Null if there is no such material, or it could not be read.
	// in_package is where a name without one is looked for.
	const Material* FindMaterial(std::string_view in_name, std::string_view in_package);

private:
	// By name, with the package.
	std::map<std::string, Material, std::less<>> materials;
};

// When anything last changed in the folders these blocks and their materials are in.
// Only to be compared with another from here.
[[nodiscard]] Error GetBlockFilesTime(const world::BlockTypes& in_blockTypes, int64_t& out_time);
}
