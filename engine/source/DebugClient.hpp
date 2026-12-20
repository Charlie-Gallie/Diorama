#pragma once

#include "Benchmark.hpp"
#include "solar/core/DebugUiHook.hpp"
#include "solar/core/Error.hpp"
#include "solar/render/AtmosphereSettings.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/LightSettings.hpp"
#include "solar/render/ShadingSettings.hpp"
#include "solar/render/VoxelModel.hpp"
#include "solar/world/Block.hpp"

#include <cstdint>
#include <vector>

namespace solar::world
{
	class EntityStore;
	class Terrain;
}

namespace solar
{
	class Renderer;
	class Window;

	// A stand-in for the client, which doesn't exist yet. It owns the fly camera, the shading
	// switches and the model browser we use to make look and density decisions, and fills in the
	// DebugUiContext that the devtools panel draws.
	//
	// It only lives in the engine because nothing else can hold it yet. Keeping it in one place
	// instead of scattered through Engine::Run means it can move to the client in one go.
	class DebugClient
	{
	public:
		[[nodiscard]] Error Initialize(Renderer& inout_renderer, world::Terrain& inout_terrain);

		// Reads input, applies anything the debug panel changed last frame and builds this frame's
		// instances from the scene and the entities. The alpha is how far between the last two ticks
		// this frame lands, for drawing what moves in ticks
		void Update(Window& inout_window, Renderer& inout_renderer, const world::EntityStore& in_entities, float in_deltaTime, float in_alpha);

		const Camera& GetCamera() const { return camera; }

		const VoxelInstance* GetInstances() const { return instances.data(); }
		int GetInstanceCount() const { return static_cast<int>(instances.size()); }
		DebugUiContext& GetDebugUi() { return debugUi; }

		// Moves to the first camera preset and times a fixed list of shading setups from it, with
		// the fly camera and the debug keys ignored until it is done
		void StartBenchmark();

		// True once a benchmark has finished and logged its results
		bool WantsToQuit() const { return benchmark.IsFinished(); }

		// The chunks the renderer holds, as a box counted in whole chunks
		struct TerrainRegion
		{
			world::ChunkCoord min;
			world::ChunkCoord size;
		};

		TerrainRegion GetTerrainRegion() const;

		// Hands every chunk in the region to the renderer, as air where the terrain holds none
		[[nodiscard]] Error UploadTerrain(Renderer& inout_renderer, const world::Terrain& in_terrain);

	private:
		void UpdateFlyCamera(Window& inout_window, float in_deltaTime);
		void UpdateSelection(Renderer& inout_renderer);
		void UpdateHotReload(Renderer& inout_renderer, float in_deltaTime);
		void BuildInstances(const world::EntityStore& in_entities, float in_alpha);

		// Uploads the selected model and the reference figure, then places both. Called again
		// whenever the panel picks a different model or density
		[[nodiscard]] Error LoadScene(Renderer& inout_renderer);

		// Registers the block types, uploads their patterns and tells the renderer which chunks it holds.
		// A stand-in for packages registering their own blocks
		[[nodiscard]] Error LoadTerrain(Renderer& inout_renderer, world::Terrain& inout_terrain);

		Camera camera;
		ShadingSettings shading;
		LightSettings lights;
		AtmosphereSettings atmosphere;
		DebugUiContext debugUi;
		Benchmark benchmark;

		// A field of ground tiles with the detailed patch in the middle, then whichever test model
		// the panel has selected, a figure for human scale and a Menger sponge to shade against.
		// The hard-coded scene's own limits. The renderer has none of its own
		static constexpr int maxInstances = 32;
		static constexpr int maxModels = 8;

		VoxelInstance sceneInstances[maxInstances];
		int sceneInstanceCount = 0;

		// The mock-up's ground tiles and patch, which the real terrain replaces. Still uploaded, so
		// turning this back on is all it takes to compare the two
		bool placeMockGround = false;

		// The scene followed by every entity with a model, rebuilt each frame
		std::vector<VoxelInstance> instances;

		// Model names an entity has asked for that nothing here has loaded, so each is reported once
		std::vector<uint32_t> unknownModels;

		// Every file the current scene was built from, so saving one in MagicaVoxel reloads it
		struct WatchedModel
		{
			const char* path = nullptr;
			int64_t loadedTime = 0;
			int64_t lastSeenTime = 0;
		};

		WatchedModel watched[maxModels];
		int watchedCount = 0;
		float sinceLastPoll = 0.0f;

		int modelIndex = 1;
		int densityIndex = 0;

		// Start unset so the first load always happens, instead of assuming the renderer was
		// given a model behind our back
		int appliedModelIndex = -1;
		int appliedDensityIndex = -1;

		bool isLooking = false;
		bool smoothNormalsKeyWasDown = false;
		bool shadowsKeyWasDown = false;
		bool occlusionKeyWasDown = false;
		bool heatmapKeyWasDown = false;
	};
}
