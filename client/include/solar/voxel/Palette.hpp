#pragma once

#include "solar/core/Math.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace solar::voxel
{
inline constexpr size_t paletteSize = 256;

inline float SrgbToLinear(uint8_t in_value)
{
	const float normalized = in_value / 255.0f;

	return normalized <= 0.04045f ? normalized / 12.92f : std::pow((normalized + 0.055f) / 1.055f, 2.4f);
}

struct Palette
{
	// Linear, not sRGB
	// Converted on load so lighting maths never has to know where the colours came from
	// Entry 0 is air and unused
	std::array<Vec4, paletteSize> colours{};
};
}
