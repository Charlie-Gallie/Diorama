#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace solar
{
// As it is written in the file, so sRGB.
struct FileColor
{
	uint8_t red = 0;
	uint8_t green = 0;
	uint8_t blue = 0;
};

// Something that many blocks are made of. MaterialFile.hpp explains its file.
struct Material
{
	std::string family;

	// From dark to light, and blended between.
	std::vector<FileColor> colors;
};

// Whether there is such a family. They are the engine's, as it decides what becomes of each with age.
bool IsFamily(std::string_view in_name);

// One of in_shadeCount shades from the first color to the last.
FileColor BlendShade(const std::vector<FileColor>& in_colors, size_t in_shade, size_t in_shadeCount);
}
