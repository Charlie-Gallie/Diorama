#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "solar/core/Error.hpp"
#include "solar/world/Block.hpp"

namespace solar::world
{
class BlockTypes;
}

namespace solar
{
// Only ever used from here, as the names of both are still to be chosen.
inline constexpr std::string_view BLOCK_EXTENSION = ".block";
inline constexpr std::string_view MATERIAL_EXTENSION = ".material";

// As it is written in the file, so sRGB.
struct FileColor
{
	uint8_t red = 0;
	uint8_t green = 0;
	uint8_t blue = 0;
};

// Every voxel of a block, as an index into its colors. X varies fastest, then Y, then Z.
using BlockDrawing = std::array<uint8_t, size_t{ world::blockVoxels } * world::blockVoxels * world::blockVoxels>;

// What one file says about one block:
//
//   solid = true           whether it stops whoever walks into it, true if left out
//   random_turn = false    whether each is turned some way that comes from where it is, false if left out
//
//   [parts]                the letters that stand for its voxels, from dark to light
//   bark = { material = "wood", shades = "abcd" }
//   glow = { colors = ["#f0b050", "#ffe8a0"], shades = "AB" }
//
//   [drawings]             which of them a block is drawn with comes from where it is
//   all = ['''...''', '''...''']
//
// A drawing is 10 lines towards +z, each of 10 groups towards +y, each of 10 letters towards +x.
// So every group is a layer as seen from above, the bottom one on the left. A full stop is air.
//
// Its name is the name of the file. Materials have a file each, since many blocks share them.
struct BlockFile
{
	bool isSolid = true;
	bool hasRandomTurn = false;

	// The first stands for air.
	std::vector<FileColor> colors;

	std::vector<BlockDrawing> drawings;
};

// Reads the files of blocks, and keeps the materials they share so that each is read once.
class BlockReader
{
public:
	// in_name has the package it is in, such as "base:stone".
	// Whatever is wrong with the file is logged with the line it is on.
	[[nodiscard]] Error Read(std::string_view in_name, BlockFile& out_block);

private:
	// By name, with the package.
	std::map<std::string, std::vector<FileColor>, std::less<>> materials;
};

// When anything last changed in the folders these blocks and their materials are in.
// Only to be compared with another from here.
[[nodiscard]] Error GetBlockFilesTime(const world::BlockTypes& in_blockTypes, int64_t& out_time);
}
