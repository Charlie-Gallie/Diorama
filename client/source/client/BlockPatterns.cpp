#include "client/BlockPatterns.hpp"

#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/voxel/Palette.hpp"
#include "solar/voxel/VoxelGrid.hpp"
#include "solar/voxel/VoxImport.hpp"
#include "world/BlockTypes.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace solar
{
	Error LoadBlockPatterns(const world::BlockTypes& in_blockTypes, Renderer& inout_renderer)
	{
		// Indexed by block type. Air has no variants, so it takes the first entry and draws nothing
		std::vector<BlockLook> looks;
		int patternCount = 0;

		for (int type = 0; type < in_blockTypes.GetCount(); ++type)
		{
			const world::BlockDefinition& definition = in_blockTypes.Get({ static_cast<uint16_t>(type) });

			looks.push_back({ .firstPattern = patternCount, .variantCount = definition.variants, .hasRandomTurn = definition.hasRandomTurn });
			patternCount += definition.variants;
		}

		// Sized once, since the patterns point into the other two
		std::vector<voxel::VoxelGrid> grids(static_cast<size_t>(patternCount));
		std::vector<voxel::Palette> palettes(static_cast<size_t>(patternCount));
		std::vector<BlockPattern> patterns(static_cast<size_t>(patternCount));

		for (int type = 0; type < in_blockTypes.GetCount(); ++type)
		{
			const world::BlockDefinition& definition = in_blockTypes.Get({ static_cast<uint16_t>(type) });

			for (int variant = 0; variant < definition.variants; ++variant)
			{
				const size_t index = static_cast<size_t>(looks[static_cast<size_t>(type)].firstPattern + variant);
				const std::string path = definition.patternPath + "_" + std::to_string(variant) + ".vox";

				if (voxel::ImportVoxFile(path.c_str(), grids[index], palettes[index]) != Error::NONE)
				{
					SOLAR_LOG_ERR(CORE, "Failed to load {}, a pattern of {}", path, definition.name);
					return Error::INVALID_DATA;
				}

				patterns[index] = { .grid = &grids[index], .palette = &palettes[index] };
			}
		}

		return inout_renderer.SetBlockPatterns(patterns.data(), patternCount, looks.data(), static_cast<int>(looks.size()));
	}
}
