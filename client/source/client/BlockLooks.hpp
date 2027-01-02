#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "packages/BlockFile.hpp"
#include "solar/core/Error.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "solar/voxel/Palette.hpp"
#include "solar/voxel/VoxelGrid.hpp"

namespace solar::world
{
class BlockTypes;
}

namespace solar
{
class Renderer;

// Works out what every kind of block and every variation looks like from the files, and hands it to the renderer.
// A variation is only worked out once the server has said that something uses it.
class BlockLooks
{
public:
	// Reads every file again. Nothing changes if any of them is wrong.
	//
	// out_wasTerrainForgotten is whether the renderer needs every chunk again.
	[[nodiscard]] Error LoadAll(
		const world::BlockTypes& in_blockTypes,
		Renderer& inout_renderer,
		bool& out_wasTerrainForgotten
	);

	// Adds the types from in_first on. One that cannot be worked out is reported, and is not drawn.
	[[nodiscard]] Error Add(const world::BlockTypes& in_blockTypes, int in_first, Renderer& inout_renderer);

private:
	// What is handed to the renderer, which only keeps it until it is uploaded.
	struct Batch
	{
		std::vector<BlockLook> looks;
		std::vector<voxel::VoxelGrid> grids;
		std::vector<voxel::Palette> palettes;

		// The palette of each grid.
		std::vector<size_t> owners;

		std::vector<BlockPattern> GetPatterns() const;

		// Repeats the last grid, as the next block has to start at a group of its own.
		void FillGroup();
	};

	// in_name has what is chosen in it.
	[[nodiscard]] Error Make(std::string_view in_name, Batch& inout_batch);

	// Something that cannot be mistaken for a block, for one that this game does not have.
	static void MakeMissing(Batch& inout_batch);

	// Null if it could not be read.
	const BlockFile* FindFile(const std::string& in_kind);

	BlockReader reader;
	std::map<std::string, BlockFile, std::less<>> files;

	// A number from 1 for everything that ages as one.
	std::map<std::string, int, std::less<>> agingSorts;
};
}
