#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "packages/BlockDrawing.hpp"
#include "packages/TomlFile.hpp"

namespace solar
{
// The shade each letter stands for, and 0 for a letter that stands for nothing.
using DrawingLetters = std::array<uint8_t, 256>;

bool IsDrawingLetter(char in_letter);

// A drawing is 10 lines towards +z, each of 10 groups towards +y, each of 10 letters towards +x.
// So every group is a layer as seen from above, the bottom one on the left. A full stop is air.
//
// Whatever is wrong with it is logged with the line it is on.
[[nodiscard]] bool ReadDrawing(
	const std::string& in_path,
	const toml::node& in_node,
	const DrawingLetters& in_letters,
	BlockDrawing& out_drawing
);
}
