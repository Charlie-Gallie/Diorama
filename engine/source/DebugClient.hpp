#pragma once

#include "Benchmark.hpp"
#include "DebugSettings.hpp"
#include "SeeThrough.hpp"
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
		player::Input SamplePlayerInput();

		const Camera& GetCamera() const { return camera; }

		const VoxelInstance* GetInstances() const { return instances.data(); }
		int GetInstanceCount() const { return static_cast<int>(instances.size()); }
		DebugUiContext& GetDebugUi() { return debugUi; }

		// Moves to the first camera preset and times a fixed list of shading setups from it, with the
		// camera and the debug keys ignored until it is done. in_quitAfter ends the run once it has
		// logged its results, for --benchmark
		void StartBenchmark(bool in_quitAfter);

		bool WantsToQuit() const { return quitAfterBenchmark && benchmark.IsFinished(); }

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

		// Holding the right button turns the fly camera, hiding the cursor. True while it does
		bool UpdateLook(Window& inout_window);

		void UpdateSettings(float in_deltaTime);
		void UpdateFlyCamera(const Vec2& in_look, float in_deltaTime);
		void UpdateFollowCamera(const Window& in_window, const Vec2& in_mouseDelta, const world::EntityStore& in_entities, float in_deltaTime, float in_alpha);

		// How far to slide the follow camera's view, right and up the screen, as a fraction of the height in view
		Vec2 UpdateSlide(const Window& in_window, const DVec3& in_velocity, float in_deltaTime);

		void UpdateSeeThrough(const world::EntityStore& in_entities, const world::Terrain& in_terrain, float in_deltaTime, float in_alpha);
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
		DebugSettings settings;
		DebugUiContext debugUi;
		Benchmark benchmark;
		bool quitAfterBenchmark = false;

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

		// Turning the follow camera with the mouse, holding Alt or dragging with the middle button
		bool isOrbiting = false;

		bool followPlayer = true;

		// The yaw the follow camera is showing, easing towards follow.yawDegrees
		float shownYaw = 45.0f;

		// The pitch it is showing, easing towards follow.pitchDegrees
		float shownPitch = -30.0f;

		// How fast the arrow keys are turning and tilting the camera, in degrees per second
		float keyTurnRate = 0.0f;
		float keyTiltRate = 0.0f;

		// Sideways scrolling not yet enough for a turn, so a trackpad swipe turns once rather than
		// creeping, and how long since any arrived, so a little left over does not count towards the next
		float sidewaysScroll = 0.0f;
		float sinceSidewaysScroll = 0.0f;

		// The height the camera looks at, eased rather than snapped so stepping up a block does not jolt
		// the whole view
		double followHeight = 0.0;
		bool hasFollowHeight = false;

		// A slide of the view easing towards where it is wanted, starting and stopping gently. Both are
		// kept along the screen rather than the world, so the player holds still on it while the camera turns
		struct Slide
		{
			Vec2 offset = { 0.0f, 0.0f };
			Vec2 speed = { 0.0f, 0.0f };

			void MoveTowards(const Vec2& in_target, float in_rate, float in_deltaTime);
		};

		SeeThrough seeThrough;

		Slide lookAhead;
		Slide cursorLean;

		// Where the cursor last asked the view to lean, kept while it is over a panel or hidden for turning
		Vec2 cursorLeanTarget = { 0.0f, 0.0f };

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
