#pragma once

#include "solar/core/DebugUiHook.hpp"
#include "solar/core/Error.hpp"
#include "solar/core/Math.hpp"
#include "solar/render/AtmosphereSettings.hpp"
#include "solar/render/LightSettings.hpp"
#include "solar/render/ShadingSettings.hpp"
#include "solar/render/TerrainRendering.hpp"
#include "solar/render/VoxelModel.hpp"
#include "solar/voxel/Palette.hpp"

#include <memory>

namespace solar
{
	struct GpuResources;
	class Window;
	struct Camera;

	class Renderer
	{
	public:
		Renderer();
		~Renderer();

		// Owns the GPU device and ImGui's global context, so it is neither copyable nor movable.
		// Declaring the destructor already suppresses the implicit moves
		Renderer(const Renderer&) = delete;
		Renderer& operator=(const Renderer&) = delete;

		[[nodiscard]] Error Initialize(Window& in_window, DebugUiCallback in_debugUiCallback = nullptr);

		// The client decides what the scene contains and submits it every frame. The renderer
		// only draws what it is handed
		void Render(
			const Camera& in_camera,
			const VoxelInstance* in_instances,
			int in_instanceCount,
			DebugUiContext& inout_debugUi
		);

		void SetShadingSettings(const ShadingSettings& in_settings) { shading = in_settings; }

		// Exposure travels with the rig because the two are tuned together, even though it is
		// applied in the present pass rather than with the lights
		void SetLightSettings(const LightSettings& in_settings) { lights = in_settings; }

		void SetAtmosphereSettings(const AtmosphereSettings& in_settings) { atmosphere = in_settings; }

		// Uploads the set of models a scene may instance, replacing whatever was there. The
		// renderer never loads files, it just gets handed data that something else worked out
		// how to fetch
		[[nodiscard]] Error SetVoxelModels(const VoxelModel* in_models, int in_count);

		// Uploads the patterns every block type is drawn with, replacing whatever was there. in_looks is
		// indexed by block type, and each look names a run of in_patterns. Chunks are resolved to their
		// patterns as they upload, so this forgets every chunk and they have to be sent again
		[[nodiscard]] Error SetBlockPatterns(const BlockPattern* in_patterns, int in_patternCount, const BlockLook* in_looks, int in_lookCount);

		// Which chunks the GPU holds: a box of them starting at in_minChunk. Moving it forgets every
		// chunk uploaded so far, so they have to be sent again
		void SetTerrainRegion(const IVec3& in_minChunk);

		// Copies chunks of blocks in, replacing what their slots held. A chunk outside the region is
		// skipped and reported
		[[nodiscard]] Error SetTerrainChunks(const TerrainChunk* in_chunks, int in_count);

	private:
		// Redoes the distance field around a box of changed blocks, in blocks from the resident corner,
		// and sends every chunk that box reaches
		[[nodiscard]] Error UploadTerrain(const IVec3& in_changedMin, const IVec3& in_changedMax);

		// Private to the renderer so no SDL type reaches this header. Null until Initialize
		std::unique_ptr<GpuResources> gpu;

		ShadingSettings shading;
		LightSettings lights;
		AtmosphereSettings atmosphere;
		int sceneWidth = 0;
		int sceneHeight = 0;

		// Laid out exactly as the shader's float4[256], so it uploads directly.
		voxel::Palette voxelPalette;

		DebugUiCallback debugUiCallback = nullptr;

		[[nodiscard]] bool EnsureSceneTexture(int in_width, int in_height);
	};
}
