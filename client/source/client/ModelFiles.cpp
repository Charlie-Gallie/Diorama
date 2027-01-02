#include "client/ModelFiles.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "packages/AssetPath.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/voxel/VoxImport.hpp"

namespace solar
{
namespace
{
// The only package there is until mods can be loaded.
constexpr std::string_view PACKAGE = "base";
constexpr std::string_view MODEL_FOLDER = "entities";
constexpr std::string_view MODEL_EXTENSION = ".vox";

// A file says nothing about how large a voxel is, and nearly everything is at the density of the world.
constexpr float VOXEL_METERS = 1.0f / 40.0f;

// One voxel for each cell of the sponge makes it 27 across, and it is meant to fill a meter.
constexpr std::string_view SPONGE = "base:menger";
constexpr float SPONGE_VOXEL_METERS = 1.0f / 27.0f;

// The frame around the block that the cursor points at.
constexpr std::string_view BLOCK_OUTLINE = "base:block_outline";
}

Error ModelFiles::Load(Renderer& inout_renderer)
{
	const std::string folder = AssetFolderOf(PACKAGE, MODEL_FOLDER);
	std::vector<std::string> names;

	// Before anything is read, so that one saved meanwhile is read again, and one with a mistake is reported once.
	if (filesystem::GetNewestModifiedTime(folder.c_str(), loadedTime) != Error::NONE ||
		filesystem::ListFiles(folder.c_str(), MODEL_EXTENSION, names) != Error::NONE)
	{
		SOLAR_LOG_ERR(CORE, "Could not look for models in {}", folder);
		return Error::FILESYSTEM_FAILURE;
	}

	lastSeenTime = loadedTime;

	std::vector<Model> loaded(names.size());
	std::vector<voxel::VoxelGrid> grids(names.size());
	std::vector<voxel::Palette> palettes(names.size());
	std::vector<VoxelModel> uploads(names.size());

	for (size_t index = 0; index < names.size(); ++index)
	{
		Model& model = loaded[index];
		model.name = std::string(PACKAGE) + ":" + names[index];
		model.isSelectable = model.name != BLOCK_OUTLINE;

		const std::string path = AssetPathOf(model.name, MODEL_FOLDER, MODEL_EXTENSION);

		if (voxel::ImportVoxFile(path.c_str(), grids[index], palettes[index]) != Error::NONE)
		{
			SOLAR_LOG_ERR(CORE, "Failed to load {}", path);
			return Error::INVALID_DATA;
		}

		const float voxelMeters = model.name == SPONGE ? SPONGE_VOXEL_METERS : VOXEL_METERS;

		uploads[index] = { .grid = &grids[index], .palette = &palettes[index], .voxelSize = voxelMeters };
		model.extentMeters = Vec3(grids[index].size) * voxelMeters;
	}

	if (const Error error = inout_renderer.SetVoxelModels(uploads.data(), static_cast<int>(uploads.size()));
		error != Error::NONE)
	{
		return error;
	}

	models = std::move(loaded);

	return Error::NONE;
}

void ModelFiles::ReloadChanged(Renderer& inout_renderer)
{
	const std::string folder = AssetFolderOf(PACKAGE, MODEL_FOLDER);
	int64_t time = 0;

	if (filesystem::GetNewestModifiedTime(folder.c_str(), time) != Error::NONE)
	{
		return;
	}

	// A save is not atomic, so one that is still going on could be read half written.
	const bool hasSettled = time != loadedTime && time == lastSeenTime;

	lastSeenTime = time;

	if (hasSettled)
	{
		SOLAR_LOG_INFO(CORE, "A model changed on disk, loading them again");
		(void)Load(inout_renderer);
	}
}

int ModelFiles::Find(std::string_view in_name) const
{
	const auto found = std::find_if(models.begin(), models.end(), [in_name](const Model& in_model)
	{
		return in_model.name == in_name;
	});

	return found != models.end() ? static_cast<int>(found - models.begin()) : -1;
}
}
