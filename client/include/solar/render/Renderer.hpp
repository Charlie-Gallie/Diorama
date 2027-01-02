#pragma once

#include "solar/client/DebugUiHook.hpp"
#include "solar/core/Error.hpp"
#include "solar/core/Math.hpp"
#include "solar/render/AtmosphereSettings.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/CutawayView.hpp"
#include "solar/render/LightSettings.hpp"
#include "solar/render/PostSettings.hpp"
#include "solar/render/ShadingSettings.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "solar/render/VoxelModel.hpp"
#include "solar/voxel/Palette.hpp"
#include "solar/world/Block.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace solar
{
class FrameCapture;
struct GpuResources;
class Window;

class Renderer
{
public:
	Renderer();
	~Renderer();

	// Owns the GPU device and ImGui's global context, so it is neither copyable nor movable.
	// Declaring the destructor already suppresses the implicit moves
	Renderer(const Renderer&) = delete;
	Renderer& operator=(const Renderer&) = delete;

	// in_isGpuChecked has the driver look for mistakes in every call, which is never done in Shipping.
	[[nodiscard]] Error Initialize(
		Window& in_window, bool in_isGpuChecked, DebugUiCallback in_debugUiCallback = nullptr
	);

	// Returns once there is room for another frame, which Render would wait for otherwise. By then whatever was read before it
	// is old, so this goes first
	void WaitUntilReady();

	// The client decides what the scene contains and submits it every frame. The renderer
	// only draws what it is handed
	void Render(
		const Camera& in_camera,
		const VoxelInstance* in_instances,
		int in_instanceCount,
		DebugUiContext& inout_debugUi
	);

	void SetShadingSettings(const ShadingSettings& in_settings)
	{
		shading = in_settings;
	}

	// Exposure travels with the rig because the two are tuned together, even though it is
	// applied in the present pass rather than with the lights
	void SetLightSettings(const LightSettings& in_settings)
	{
		lights = in_settings;
	}

	void SetAtmosphereSettings(const AtmosphereSettings& in_settings)
	{
		atmosphere = in_settings;
	}

	void SetPostSettings(const PostSettings& in_settings)
	{
		post = in_settings;
	}

	// What is cut away around the player. The maps are read during Render, so they have to last until then
	void SetCutaway(const CutawayView& in_view)
	{
		cutaway = in_view;
	}

	// The block shown at the bottom of the screen as the one the player holds. Air shows nothing.
	void SetHeldBlock(world::BlockEntry in_block)
	{
		heldBlock = in_block;
	}

	// Saves the next frame drawn as a PNG, without the UI, at a path beside the executable. That frame waits for the
	// GPU, so it is only for a DevScript
	void SaveNextFrame(std::string_view in_path)
	{
		savedFramePath = in_path;
	}

	// Uploads the set of models a scene may instance, replacing whatever was there. The
	// renderer never loads files, it just gets handed data that something else worked out
	// how to fetch
	[[nodiscard]] Error SetVoxelModels(const VoxelModel* in_models, int in_count);

	// Uploads the patterns every block type is drawn with, replacing whatever was there. in_looks is
	// indexed by block type, and each look names a run of in_patterns.
	// Chunks are resolved to the numbers of their patterns as they upload, so if any look changed then every
	// chunk is forgotten and has to be sent again, which out_wasTerrainForgotten says.
	[[nodiscard]] Error SetBlockPatterns(
		std::span<const BlockPattern> in_patterns,
		std::span<const BlockLook> in_looks,
		bool& out_wasTerrainForgotten
	);

	// Adds the types that come after the ones there are. Each look names a run of in_patterns, counted from its start.
	// If anything fails, the types are there but are not drawn.
	[[nodiscard]] Error AddBlockPatterns(
		std::span<const BlockPattern> in_patterns,
		std::span<const BlockLook> in_looks
	);

	// Where the loaded terrain is centered and how far out and down from there it is sure to reach, in meters.
	// Everything fades into the sky before that distance, so the edge of what is loaded never shows
	void SetTerrainFade(const Vec3& in_centre, float in_radius, float in_depth)
	{
		terrainFadeCentre = in_centre;
		terrainFadeRadius = in_radius;
		terrainFadeDepth = in_depth;
	}

	// How many chunks the GPU holds along each axis, which is the size of the region
	static IVec3 GetTerrainRegionSize();

	// Which chunks the GPU holds: a box of them starting at in_minChunk. Moving it keeps every chunk
	// still inside, and the ones that came into it are air until they are sent
	[[nodiscard]] Error SetTerrainRegion(const IVec3& in_minChunk);

	// Copies chunks of blocks in, replacing what their slots held. A chunk outside the region is
	// skipped and reported
	[[nodiscard]] Error SetTerrainChunks(const TerrainChunk* in_chunks, int in_count);

	// Null for a type that has none.
	const BlockLook* FindBlockLook(world::BlockType in_type) const;

private:
	// A chunk that changed, counted in chunks from the resident corner. One with nothing solid in it
	// before or after cannot change its neighbours' distances, so only its own are redone
	struct ChangedChunk
	{
		IVec3 chunk;
		bool reachesNeighbours = true;
	};

	// Sends the chunks resolved into the terrain transfer buffer, in the same order, then redoes the
	// distance field around each of them on the GPU
	[[nodiscard]] Error UploadTerrain(const std::vector<ChangedChunk>& in_changedChunks);

	// Private to the renderer so no SDL type reaches this header. Null until Initialize
	std::unique_ptr<GpuResources> gpu;

	// Made the first time a frame is saved. Declared after what it was made from, so it goes first
	std::unique_ptr<FrameCapture> frameCapture;
	std::string savedFramePath;

	ShadingSettings shading;
	LightSettings lights;
	AtmosphereSettings atmosphere;
	PostSettings post;
	CutawayView cutaway;
	world::BlockEntry heldBlock;
	Vec3 terrainFadeCentre = { 0.0f, 0.0f, 0.0f };
	float terrainFadeRadius = 1000.0f;
	float terrainFadeDepth = 1000.0f;
	int sceneWidth = 0;
	int sceneHeight = 0;

	// What blending carries from one frame to the next
	Camera lastCamera;
	int blendedFrames = 0;
	int stillFrames = 0;

	// Laid out exactly as the shader's float4[256], so it uploads directly.
	voxel::Palette voxelPalette;

	DebugUiCallback debugUiCallback = nullptr;

	[[nodiscard]] bool EnsureSceneTexture(int in_width, int in_height);
};
}
