#include "client/BlockPatterns.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "packages/BlockFile.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/voxel/Palette.hpp"
#include "solar/voxel/VoxelGrid.hpp"
#include "world/BlockTypes.hpp"

namespace solar
{
namespace
{
voxel::Palette MakePalette(const std::vector<FileColor>& in_colors)
{
	voxel::Palette palette;

	// The first is air, which has no color.
	for (size_t index = 1; index < in_colors.size(); ++index)
	{
		const FileColor& color = in_colors[index];

		palette.colours[index] = Vec4(
			voxel::SrgbToLinear(color.red), voxel::SrgbToLinear(color.green), voxel::SrgbToLinear(color.blue), 1.0f
		);
	}

	return palette;
}
}

Error LoadBlockPatterns(
	const world::BlockTypes& in_blockTypes,
	Renderer& inout_renderer,
	bool& out_wasTerrainForgotten
)
{
	out_wasTerrainForgotten = false;

	const auto typeCount = static_cast<size_t>(in_blockTypes.GetCount());

	// Indexed by block type. Air is the first, and has nothing to draw.
	std::vector<BlockLook> looks(typeCount);
	std::vector<voxel::Palette> palettes(typeCount);
	std::vector<voxel::VoxelGrid> grids;

	// The type each grid belongs to.
	std::vector<size_t> owners;

	BlockReader reader;

	for (size_t type = world::airBlock.value + 1; type < typeCount; ++type)
	{
		const world::BlockDefinition& definition = in_blockTypes.Get({ static_cast<uint16_t>(type) });
		BlockFile block;

		if (const Error error = reader.Read(definition.name, block); error != Error::NONE)
		{
			return error;
		}

		looks[type] = {
			.firstPattern = static_cast<int>(grids.size()),
			.variantCount = static_cast<int>(block.drawings.size()),
			.hasRandomTurn = block.hasRandomTurn,
		};
		palettes[type] = MakePalette(block.colors);

		for (const BlockDrawing& drawing : block.drawings)
		{
			grids.push_back({ .size = IVec3(world::blockVoxels), .materials = { drawing.begin(), drawing.end() } });
			owners.push_back(type);
		}
	}

	// Made last, since they point into the other two.
	std::vector<BlockPattern> patterns;

	for (size_t index = 0; index < grids.size(); ++index)
	{
		patterns.push_back({ .grid = &grids[index], .palette = &palettes[owners[index]] });
	}

	return inout_renderer.SetBlockPatterns(
		patterns.data(), static_cast<int>(patterns.size()), looks.data(), static_cast<int>(looks.size()),
		out_wasTerrainForgotten
	);
}
}
