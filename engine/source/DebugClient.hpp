#pragma once

#include "Benchmark.hpp"
#include "cutaway/Cutaway.hpp"
#include "DebugSettings.hpp"
#include "DevScript.hpp"
#include "player/Controls.hpp"
#include "player/FollowCamera.hpp"
#include "player/Steering.hpp"
#include "solar/core/DebugUiHook.hpp"
#include "solar/core/Error.hpp"
#include "solar/player/Player.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/VoxelModel.hpp"
#include "solar/world/Block.hpp"
#include "world/CharacterMotor.hpp"
#include "world/TerrainStreamer.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace solar::world
{
	class EntityStore;
	class Terrain;
}

namespace solar
{
	class ModuleRuntime;
	class Renderer;
	class Window;

	// A stand-in for the client, which doesn't exist yet. It owns the camera, turns the keys and the
	// cursor into the player's input, loads the test models and fills in the DebugUiContext the devtools
	// panel draws.
	//
	// It only lives in the engine because nothing else can hold it yet. Keeping it in one place
	// instead of scattered through Engine::Run means it can move to the client in one go.
	class DebugClient
	{
	public:
		[[nodiscard]] Error Initialize(Renderer& inout_renderer, world::Terrain& inout_terrain);

		// Reads input, moves the camera, applies anything the debug panel changed last frame and builds
		// this frame's instances from the scene and the entities. The alpha is how far between the last
		// two ticks this frame lands, for drawing what moves in ticks
		void Update(Window& inout_window, Renderer& inout_renderer, const world::EntityStore& in_entities, const world::Terrain& in_terrain, const ModuleRuntime& in_modules, float in_deltaTime, float in_alpha);

		// What the player asks for this tick, from the keys as they are now, any presses since the last
		// tick and the block under the cursor. Called once a tick, so a tap between two frames is not
		// lost or doubled
		player::Input SamplePlayerInput(const world::EntityStore& in_entities);

		const Camera& GetCamera() const { return camera; }

		const VoxelInstance* GetInstances() const { return instances.data(); }
		int GetInstanceCount() const { return static_cast<int>(instances.size()); }
		DebugUiContext& GetDebugUi() { return debugUi; }

		// Moves to the first camera preset and times a fixed list of shading setups from it, with the
		// camera and the debug keys ignored until it is done. in_quitAfter ends the run once it has
		// logged its results, for --benchmark
		void StartBenchmark(bool in_quitAfter);

		// Plays the game from a file of commands and then asks to quit, for --script. The default settings are used and
		// nothing is saved, so it is the same each time
		[[nodiscard]] Error StartScript(std::string_view in_path);
		bool IsScripted() const { return script.IsRunning(); }

		bool WantsToQuit() const { return (quitAfterBenchmark && benchmark.IsFinished()) || script.IsFinished(); }

		// True once, after the panel asked for the terrain to be generated again
		bool ConsumeRegenerateRequest();

		// Writes the settings if they have changed. They are saved while running too, so this only catches
		// what was changed in the last moment before closing
		void SaveSettings();

		// Where the terrain should be streamed around: the player while following, or where the fly
		// camera is looking
		DVec3 GetStreamingFocus(const world::EntityStore& in_entities, const world::Terrain& in_terrain) const;

		// For the panel's readouts
		void SetStreamingStatus(const world::TerrainStreamer::Status& in_status) { streamingStatus = in_status; }

	private:
		void UpdateDebugKeys();

		// Holding the right button while flying or Alt while following turns the camera, hiding the cursor. True while it does
		bool UpdateLook(Window& inout_window);

		void UpdateSettings(float in_deltaTime);
		void UpdateScript(Renderer& inout_renderer, const world::EntityStore& in_entities);

		void UpdateFlyCamera(const Vec2& in_look, float in_deltaTime);
		void UpdateFollowCamera(const Window& in_window, const Vec2& in_mouseDelta, const world::EntityStore& in_entities, float in_deltaTime, float in_alpha);

		void UpdateCutaway(const world::EntityStore& in_entities, const world::Terrain& in_terrain, float in_deltaTime, float in_alpha);
		void UpdateCursor(Window& inout_window, const world::Terrain& in_terrain);
		void UpdateSelection(Renderer& inout_renderer);
		void UpdateHotReload(Renderer& inout_renderer, float in_deltaTime);
		void UpdateReadouts(const world::EntityStore& in_entities, const world::Terrain& in_terrain, const ModuleRuntime& in_modules);
		void BuildInstances(const world::EntityStore& in_entities, float in_alpha);

		// Uploads every model the scene and the entities use, then places the test props. Called again
		// whenever the panel picks a different model, or what is shown changes
		[[nodiscard]] Error LoadScene(Renderer& inout_renderer);

		// Registers the block types and uploads their patterns. A stand-in for packages registering their
		// own blocks
		[[nodiscard]] Error LoadTerrain(Renderer& inout_renderer, world::Terrain& inout_terrain);

		Camera camera;

		// Walking and the camera that follows, from what is pressed to where it looks from
		player::Controls controls;
		player::Steering steering;
		player::FollowCamera followCamera;

		DebugSettings settings;
		DebugUiContext debugUi;
		Benchmark benchmark;
		bool quitAfterBenchmark = false;
		DevScript script;

		bool isPanelVisible = true;
		bool startBenchmarkRequested = false;
		bool regenerateRequested = false;

		// The hard-coded scene's own limits. The renderer has none of its own
		static constexpr int maxInstances = 32;
		static constexpr int maxModels = 8;

		VoxelInstance sceneInstances[maxInstances];
		int sceneInstanceCount = 0;

		bool appliedShowTestProps = true;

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

		// Start unset so the first load always happens, instead of assuming the renderer was
		// given a model behind our back
		int appliedModelIndex = -1;

		// Looking with the cursor hidden: right-dragging the fly camera, or holding Alt while following
		bool isLooking = false;

		bool followPlayer = true;

		// The yaw the settings were last left at, to tell when something else has changed it
		float shownYaw = 45.0f;

		Cutaway cutaway;

		// The block face under the cursor this frame, handed to the player each tick
		bool cursorOnBlock = false;
		world::BlockHit cursorHit;
		std::string cursorBlockName;

		std::vector<DebugUiContext::Module> moduleReadouts;
		world::TerrainStreamer::Status streamingStatus;

		bool smoothNormalsKeyWasDown = false;
		bool shadowsKeyWasDown = false;
		bool occlusionKeyWasDown = false;
		bool heatmapKeyWasDown = false;

		bool resetRequested = false;

		// What the settings file holds, what the settings were when last looked at, and how long ago that was
		std::string savedSettings;
		std::string lastSeenSettings;
		float sinceSettingsPoll = 0.0f;

		// A benchmark sets everything up for itself, so what it changes is put back afterwards
		DebugSettings settingsBeforeBenchmark;
		Camera cameraBeforeBenchmark;
		bool followedBeforeBenchmark = false;
	};
}
