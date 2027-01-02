#include "Noise.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "Hash.hpp"

namespace
{
// Sixteen directions round the circle, so a lattice point picks a gradient without any trigonometry.
constexpr std::array<std::array<float, 2>, 16> GRADIENTS = { {
	{ 1.0f, 0.0f },
	{ 0.924f, 0.383f },
	{ 0.707f, 0.707f },
	{ 0.383f, 0.924f },
	{ 0.0f, 1.0f },
	{ -0.383f, 0.924f },
	{ -0.707f, 0.707f },
	{ -0.924f, 0.383f },
	{ -1.0f, 0.0f },
	{ -0.924f, -0.383f },
	{ -0.707f, -0.707f },
	{ -0.383f, -0.924f },
	{ 0.0f, -1.0f },
	{ 0.383f, -0.924f },
	{ 0.707f, -0.707f },
	{ 0.924f, -0.383f },
} };
}

int64_t FloorDivide(int64_t in_value, int64_t in_divisor)
{
	const int64_t quotient = in_value / in_divisor;

	return (in_value % in_divisor != 0 && in_value < 0) ? quotient - 1 : quotient;
}

float Perlin(const NoisePoint& in_point, int64_t in_spacing, uint64_t in_seed)
{
	int64_t cellX = FloorDivide(in_point.x, in_spacing);
	int64_t cellZ = FloorDivide(in_point.z, in_spacing);

	const auto spacing = static_cast<float>(in_spacing);
	float fractionX = (static_cast<float>(in_point.x - cellX * in_spacing) + in_point.offsetX) / spacing;
	float fractionZ = (static_cast<float>(in_point.z - cellZ * in_spacing) + in_point.offsetZ) / spacing;

	// An offset can carry the point into a neighboring cell.
	const float wholeX = std::floor(fractionX);
	const float wholeZ = std::floor(fractionZ);
	cellX += static_cast<int64_t>(wholeX);
	cellZ += static_cast<int64_t>(wholeZ);
	fractionX -= wholeX;
	fractionZ -= wholeZ;

	auto corner = [&](int64_t in_offsetX, int64_t in_offsetZ)
	{
		const auto& gradient = GRADIENTS[Hash(cellX + in_offsetX, 0, cellZ + in_offsetZ, in_seed) >> 60];

		return gradient[0] * (fractionX - static_cast<float>(in_offsetX)) +
			gradient[1] * (fractionZ - static_cast<float>(in_offsetZ));
	};

	auto fade = [](float in_t)
	{
		return in_t * in_t * in_t * (in_t * (in_t * 6.0f - 15.0f) + 10.0f);
	};

	const float u = fade(fractionX);
	const float v = fade(fractionZ);

	const float near = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * u;
	const float far = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * u;

	return near + (far - near) * v;
}

float Fractal(const NoisePoint& in_point, int64_t in_spacing, int in_octaves, uint64_t in_seed)
{
	float total = 0.0f;
	float amplitude = 1.0f;
	int64_t spacing = in_spacing;

	for (int octave = 0; octave < in_octaves && spacing >= 2; ++octave)
	{
		total += Perlin(in_point, spacing, in_seed + static_cast<uint64_t>(octave) * 0x51ull) * amplitude;
		amplitude *= 0.5f;
		spacing /= 2;
	}

	return total;
}

float SmoothStep(float in_from, float in_to, float in_value)
{
	const float t = std::clamp((in_value - in_from) / (in_to - in_from), 0.0f, 1.0f);

	return t * t * (3.0f - 2.0f * t);
}
