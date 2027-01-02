#include "AirDistances.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>

#include "SceneShared.hlsli"
#include "solar/core/Assert.hpp"

namespace solar
{
namespace
{
constexpr int FURTHEST = std::numeric_limits<uint8_t>::max() - shader::voxelAir;

// Distances along X, from one end of a row to the other and back.
void MeasureAlongRow(int in_width, uint8_t* inout_row)
{
	for (int place = 1; place < in_width; ++place)
	{
		inout_row[place] = static_cast<uint8_t>(std::min<int>(inout_row[place], inout_row[place - 1] + 1));
	}

	for (int place = in_width - 2; place >= 0; --place)
	{
		inout_row[place] = static_cast<uint8_t>(std::min<int>(inout_row[place], inout_row[place + 1] + 1));
	}
}

// What a row can have through another that is this far from it. The compiler does many voxels of this at once.
void TakeNearer(int in_width, uint8_t in_away, const uint8_t* in_other, uint8_t* inout_row)
{
	for (int place = 0; place < in_width; ++place)
	{
		inout_row[place] = std::min(inout_row[place], std::max(in_other[place], in_away));
	}
}

// Takes the distances along one more axis into account, a row of X at a time. in_place is where a row is along that axis
// out of in_count, and in_stride how far apart its neighbors are in memory.
void SpreadToRow(
	int in_width, int in_place, int in_count, std::ptrdiff_t in_stride, const uint8_t* in_row, uint8_t* out_row
)
{
	std::copy_n(in_row, in_width, out_row);

	// Further rows cannot be nearer than what the row already has.
	for (int away = 1; away < *std::max_element(out_row, out_row + in_width); ++away)
	{
		if (in_place >= away)
		{
			TakeNearer(in_width, static_cast<uint8_t>(away), in_row - away * in_stride, out_row);
		}

		if (in_place + away < in_count)
		{
			TakeNearer(in_width, static_cast<uint8_t>(away), in_row + away * in_stride, out_row);
		}
	}
}
}

void StoreAirDistances(const IVec3& in_size, std::vector<uint8_t>& inout_voxels)
{
	const std::ptrdiff_t layer = static_cast<std::ptrdiff_t>(in_size.x) * in_size.y;

	SOLAR_ASSERT(
		static_cast<std::ptrdiff_t>(inout_voxels.size()) == layer * in_size.z, "There are {} voxels", inout_voxels.size()
	);

	std::vector<uint8_t> distances(inout_voxels.size());
	std::vector<uint8_t> spread(inout_voxels.size());

	std::transform(inout_voxels.begin(), inout_voxels.end(), distances.begin(), [](uint8_t in_voxel)
	{
		return static_cast<uint8_t>(in_voxel == 0 ? FURTHEST : 0);
	});

	// The distance along whichever axis is furthest can be found an axis at a time.
	for (int z = 0; z < in_size.z; ++z)
	{
		for (int y = 0; y < in_size.y; ++y)
		{
			MeasureAlongRow(in_size.x, distances.data() + z * layer + static_cast<std::ptrdiff_t>(y) * in_size.x);
		}

		for (int y = 0; y < in_size.y; ++y)
		{
			const std::ptrdiff_t row = z * layer + static_cast<std::ptrdiff_t>(y) * in_size.x;
			SpreadToRow(in_size.x, y, in_size.y, in_size.x, distances.data() + row, spread.data() + row);
		}
	}

	for (int z = 0; z < in_size.z; ++z)
	{
		for (int y = 0; y < in_size.y; ++y)
		{
			const std::ptrdiff_t row = z * layer + static_cast<std::ptrdiff_t>(y) * in_size.x;
			SpreadToRow(in_size.x, z, in_size.z, layer, spread.data() + row, distances.data() + row);
		}
	}

	for (size_t voxel = 0; voxel < inout_voxels.size(); ++voxel)
	{
		if (inout_voxels[voxel] == 0)
		{
			inout_voxels[voxel] = static_cast<uint8_t>(shader::voxelAir + distances[voxel]);
		}
	}
}
}
