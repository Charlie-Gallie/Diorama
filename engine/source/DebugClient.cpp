#include "DebugClient.hpp"

#include "modules/ModuleRuntime.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Input.hpp"
#include "solar/platform/Window.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/voxel/VoxImport.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace solar
{
	namespace
	{
		// Radians per pixel of mouse motion
		constexpr float lookSensitivity = 0.0025f;

		constexpr float minPitch = glm::radians(-89.9f);
		constexpr float maxPitch = glm::radians(89.9f);

		// The fly camera's speeds in metres per second
		constexpr float flySpeed = 4.0f;
		constexpr float fastFlySpeed = 16.0f;

		// Roughly chest height on a person, which is what the presets and the follow camera look at
		constexpr Vec3 sceneTarget = { 0.0f, 0.9f, 0.0f };
		constexpr float followTargetHeight = 0.9f;

		// The follow camera's limits: metres of height in view, and pitch, so it never lays the view flat or
		// looks straight down
		constexpr float minFollowExtent = 3.0f;
		constexpr float maxFollowExtent = 48.0f;
		constexpr float minFollowPitch = -75.0f;
		constexpr float maxFollowPitch = -15.0f;

		// How much one notch of a mouse wheel zooms, and Z and X per second. A trackpad sends fractions of
		// a notch, so it zooms smoothly by the same rule
		constexpr float zoomPerNotch = 0.12f;
		constexpr float zoomPerSecond = 1.5f;

		// Sideways scrolling, from a trackpad swipe or a tilting wheel, that makes one turn, and how long
		// it may pause before what is left over is forgotten
		constexpr float scrollPerTurn = 2.5f;
		constexpr float sidewaysScrollTimeout = 0.35f;

		// How quickly the shown yaw catches up with the turn asked for, and the camera's height with the
		// player's, per second. Fast enough to keep up with a jump, slow enough to turn a step into a glide
		constexpr float turnRate = 14.0f;
		constexpr float followHeightRate = 10.0f;

		// How quickly the view slides, per second. Ahead of the player it is slow, so a few steps to one side
		// barely move it, and towards the cursor quick enough to feel attached to the hand
		constexpr float lookAheadRate = 3.0f;
		constexpr float cursorLeanRate = 9.0f;

		// The speed in metres per second that slides the view all the way ahead, between a walk and a sprint
		constexpr float fullLookAheadSpeed = 6.0f;

		// The cursor moves freely this far from the middle before the view leans, where 1 is the top or
		// bottom edge
		constexpr float cursorLeanDeadZone = 0.25f;

		// The furthest both slides together can take the player from the middle, as a fraction of the height
		// in view, where half would be the edge
		constexpr float maxSlide = 0.35f;

		// The arrow keys turn and tilt the camera at these speeds in degrees per second while held, and it
		// stays where they are let go. The speed reaches what the keys ask for at this rate per second, so a
		// turn starts and stops in about a tenth of a second rather than with a jolt
		constexpr float keyTurnSpeed = 120.0f;
		constexpr float keyTiltSpeed = 45.0f;
		constexpr float keyResponse = 20.0f;

		// How far the cursor looks for a block
		constexpr double cursorReach = 200.0;

		// Flying, the terrain is streamed around what the middle of the view rests on within this reach,
		// or around a point this far ahead when it rests on nothing
		constexpr double flyFocusReach = 200.0;
		constexpr double flyFocusAhead = 40.0;

		// How often the settings are checked for having changed
		constexpr float settingsPollInterval = 0.5f;

		// What the scene loads. A .vox file says nothing about how big a voxel is, so every size here
		// comes from the code rather than from the data
		constexpr const char* characterPath = "game/base/assets/entities/character.vox";
		constexpr float characterVoxelSize = 1.0f / 40.0f;

		// Debug blocks of a known size, kept in the scene because a shape that is corners and
		// holes at several scales at once is where shading problems show up first.
		//
		// Uploaded once as a 1 m cube. One voxel per Menger cell means iteration 3 is 27 across
		// whatever it fills, so it is 27 voxels per metre here and 54 for the half-size one the sponge
		// module spawns
		constexpr const char* mengerPath = "game/base/assets/entities/menger.vox";
		constexpr float mengerVoxelSize = 1.0f / 27.0f;

		// The frame the player module puts round the block under the cursor
		constexpr const char* blockOutlinePath = "game/base/assets/entities/block_outline.vox";
		constexpr float blockOutlineVoxelSize = 1.0f / 40.0f;

		// Indices into the models LoadScene uploads
		enum SceneModel
		{
			TEST_MODEL,
			CHARACTER,
			MENGER,
			BLOCK_OUTLINE,

			SCENE_MODEL_COUNT
		};

		// What an entity's model name means here. A stand-in for a model registry, which arrives once
		// packages carry their own assets
		struct NamedModel
		{
			std::string_view name;
			int model;
		};

		constexpr NamedModel namedModels[] = {
			{ "base:character", CHARACTER },
			{ "base:menger", MENGER },
			{ "base:block_outline", BLOCK_OUTLINE },
		};

		// How often the model files are checked for having been written. Often enough to feel
		// immediate, rarely enough that the cost of asking the OS never matters
		constexpr float hotReloadInterval = 0.25f;

		// The block types generate_blocks.py writes into game/base/assets/blocks, and how many variants it
		// writes of each. A stand-in for the base package registering its own blocks
		struct BlockSource
		{
			const char* name;
			int variants;
		};

		constexpr BlockSource blockSources[] = {
			{ "grass", 4 },
			{ "grass_lush", 4 },
			{ "grass_dry", 4 },
			{ "grass_moss", 4 },
			{ "grass_flowers", 4 },
			{ "dirt", 4 },
			{ "gravel", 4 },
			{ "rock", 4 },
			{ "rock_pale", 4 },
			{ "rock_dark", 4 },
			{ "rock_moss", 4 },
			{ "stone", 4 },
			{ "path", 4 },
			{ "wood", 4 },
			{ "leaf", 4 },
			{ "brick", 4 },
			{ "plaster", 4 },
			{ "plaster_warm", 4 },
			{ "plaster_cool", 4 },
			{ "timber", 4 },
			{ "planks", 4 },
			{ "tile_slope", 4 },
			{ "tile_corner", 1 },
			{ "slate_slope", 4 },
			{ "slate_corner", 1 },
			{ "thatch_slope", 4 },
			{ "thatch_corner", 1 },
			{ "awning_red", 1 },
			{ "awning_green", 1 },
			{ "awning_blue", 1 },
			{ "awning_cream", 1 },
			{ "shutter_red", 1 },
			{ "shutter_green", 1 },
			{ "shutter_blue", 1 },
			{ "window", 1 },
			{ "flowers", 4 },
			{ "crate", 1 },
			{ "lantern", 1 },
			{ "shelf", 4 },
			{ "fence", 1 },
			{ "rug", 1 },
		};

		constexpr int cameraPresetCount = 6;
		constexpr int modelCount = 2;

		constexpr const char* modelNames[modelCount] = { "Shapes", "Car" };

		// The test props, both at the world density
		constexpr const char* modelPaths[modelCount] = {
			"game/base/assets/entities/shapes.vox",
			"game/base/assets/entities/car.vox",
		};
		constexpr float testModelVoxelSize = 1.0f / 40.0f;

		// Presets are described by the vertical extent they frame, because that is what is actually
		// being chosen. The distance then falls out of it and the field of view. A narrow field of
		// view from a long way back is how the near-orthographic look is reached without an
		// orthographic projection
		Camera MakeViewPreset(
			const Vec3& in_target,
			float in_yawDegrees,
			float in_pitchDegrees,
			float in_viewMetres,
			float in_fovYDegrees
		)
		{
			const float distance = OrbitDistanceForExtent(in_viewMetres, glm::radians(in_fovYDegrees));

			return MakeOrbitCamera(in_target, in_yawDegrees, in_pitchDegrees, distance, in_fovYDegrees);
		}

		// Latched, so holding a key toggles once rather than once a frame
		bool Pressed(input::Key in_key, bool& inout_wasDown)
		{
			const bool down = input::IsKeyDown(in_key);
			const bool pressed = down && inout_wasDown == false;

			inout_wasDown = down;

			return pressed;
		}

		// The nearest multiple of in_step, or the angle itself when turning is free
		// The nearest step, nudged by the offset when that step looks straight along the grid. Diagonals
		// are left exact because they already cut across it
		float SnapAngle(float in_degrees, float in_step, float in_offset)
		{
			if (in_step <= 0.0f)
			{
				return in_degrees;
			}

			const float snapped = std::round(in_degrees / in_step) * in_step;
			const bool alongGrid = std::fabs(std::remainder(snapped, 90.0f)) < 0.01f;

			return alongGrid ? snapped + in_offset : snapped;
		}

		// Built on first use rather than at namespace scope, because the angles go through sin and
		// cos so they cannot be a constant expression
		const CameraPreset* CameraPresets()
		{
			// clang-format off
			static const CameraPreset presets[cameraPresetCount] = {
				{ "Gameplay",      "12 m of height in view, 30 deg",   MakeViewPreset(sceneTarget, 45.0f, -35.0f, 12.0f, 30.0f) },
				{ "Gameplay wide", "24 m of height in view, 30 deg",   MakeViewPreset(sceneTarget, 45.0f, -35.0f, 24.0f, 30.0f) },
				{ "Near ortho",    "12 m framed from far back, 6 deg", MakeViewPreset(sceneTarget, 45.0f, -35.0f, 12.0f,  6.0f) },
				{ "Steep",         "7 m, pitched down for indoors",   MakeViewPreset(sceneTarget, 45.0f, -58.0f,  7.0f, 30.0f) },
				{ "Eye level",     "3 m, stood on the ground",        MakeViewPreset(sceneTarget, 24.0f,  -4.0f,  3.0f, 32.0f) },
				{ "Front",         "5 m, flat on for silhouettes",    MakeViewPreset(sceneTarget,  0.0f,  -8.0f,  5.0f, 25.0f) }
			};
			// clang-format on

			return presets;
		}
	}

	Error DebugClient::Initialize(Renderer& inout_renderer, world::Terrain& inout_terrain)
	{
		// Whatever the file says, only what this build has can be chosen
		LoadDebugSettings(settings);
		settings.modelIndex = glm::clamp(settings.modelIndex, 0, modelCount - 1);
		savedSettings = WriteDebugSettings(settings);
		lastSeenSettings = savedSettings;

		camera = CameraPresets()[0].camera;
		shownYaw = settings.follow.yawDegrees;
		shownPitch = settings.follow.pitchDegrees;

		debugUi.isPanelVisible = &isPanelVisible;
		debugUi.camera = &camera;
		debugUi.followPlayer = &followPlayer;
		debugUi.follow = &settings.follow;
		debugUi.cameraPresets = CameraPresets();
		debugUi.cameraPresetCount = cameraPresetCount;
		debugUi.shading = &settings.shading;
		debugUi.lights = &settings.lights;
		debugUi.atmosphere = &settings.atmosphere;
		debugUi.post = &settings.post;
		debugUi.resetSettings = &resetRequested;
		debugUi.startBenchmark = &startBenchmarkRequested;
		debugUi.showTestProps = &settings.showTestProps;
		debugUi.modelIndex = &settings.modelIndex;
		debugUi.modelNames = modelNames;
		debugUi.modelCount = modelCount;
		debugUi.regenerateTerrain = &regenerateRequested;

		// Loaded here rather than on the first Update, so a missing asset fails at startup with a
		// clear message instead of giving us a black first frame
		const Error loadError = LoadScene(inout_renderer);

		if (loadError != Error::NONE)
		{
			return loadError;
		}

		appliedModelIndex = settings.modelIndex;

		return LoadTerrain(inout_renderer, inout_terrain);
	}

	Error DebugClient::LoadTerrain(Renderer& inout_renderer, world::Terrain& inout_terrain)
	{
		constexpr int typeCount = static_cast<int>(std::size(blockSources));

		int patternCount = 0;

		for (const BlockSource& source : blockSources)
		{
			patternCount += source.variants;
		}

		std::vector<voxel::VoxelGrid> grids(patternCount);
		std::vector<voxel::Palette> palettes(patternCount);
		std::vector<BlockPattern> patterns(patternCount);
		std::vector<world::BlockType> types(typeCount);
		std::vector<BlockLook> typeLooks(typeCount);

		int index = 0;

		for (int type = 0; type < typeCount; ++type)
		{
			types[type] = inout_terrain.RegisterBlockType(std::string("base:") + blockSources[type].name);
			typeLooks[type] = { index, blockSources[type].variants };

			for (int variant = 0; variant < blockSources[type].variants; ++variant, ++index)
			{
				const std::string path = std::string("game/base/assets/blocks/") + blockSources[type].name + "_" + std::to_string(variant) + ".vox";

				if (voxel::ImportVoxFile(path.c_str(), grids[index], palettes[index]) != Error::NONE)
				{
					SOLAR_LOG_ERR(CORE, "Failed to load block pattern {}", path);
					return Error::INVALID_DATA;
				}

				patterns[index].grid = &grids[index];
				patterns[index].palette = &palettes[index];
			}
		}

		// Indexed by block type, so air takes the first entry and draws nothing
		std::vector<BlockLook> looks(inout_terrain.GetBlockTypeCount());

		for (int type = 0; type < typeCount; ++type)
		{
			looks[types[type]] = typeLooks[type];
		}

		const Error patternError = inout_renderer.SetBlockPatterns(patterns.data(), patternCount, looks.data(), static_cast<int>(looks.size()));

		if (patternError != Error::NONE)
		{
			return patternError;
		}

		return Error::NONE;
	}

	DVec3 DebugClient::GetStreamingFocus(const world::EntityStore& in_entities, const world::Terrain& in_terrain) const
	{
		if (followPlayer && player::GetControlled().IsValid())
		{
			return in_entities.GetTransform(player::GetControlled()).position;
		}

		// Flying, it is what the middle of the view rests on, since the camera itself may be far back
		// or high above. Where that is nothing, a point ahead, which brings the terrain there in
		const CameraBasis basis = GetCameraBasis(camera);
		const DVec3 origin = { camera.position.x, camera.position.y, camera.position.z };
		const DVec3 forward = { basis.forward.x, basis.forward.y, basis.forward.z };

		world::BlockHit hit;

		if (world::RaycastBlocks(in_terrain, origin, forward, flyFocusReach, hit))
		{
			return hit.point;
		}

		return origin + forward * flyFocusAhead;
	}

	Error DebugClient::LoadScene(Renderer& inout_renderer)
	{
		const struct
		{
			const char* path;
			float voxelSize;
		} sources[SCENE_MODEL_COUNT] = {
			{ modelPaths[settings.modelIndex], testModelVoxelSize },
			{ characterPath, characterVoxelSize },
			{ mengerPath, mengerVoxelSize },
			{ blockOutlinePath, blockOutlineVoxelSize },
		};

		// Recorded before anything is read rather than after, so a file that fails to parse is not
		// retried on every poll until it changes again
		for (int index = 0; index < SCENE_MODEL_COUNT; ++index)
		{
			watched[index].path = sources[index].path;
			watched[index].loadedTime = 0;

			// A missing file is about to be reported by the import anyway
			(void)filesystem::GetModifiedTime(sources[index].path, watched[index].loadedTime);

			watched[index].lastSeenTime = watched[index].loadedTime;
		}

		watchedCount = SCENE_MODEL_COUNT;

		// The grids have to outlive the upload, so they stay in scope until it has happened
		voxel::VoxelGrid grids[SCENE_MODEL_COUNT];
		voxel::Palette palettes[SCENE_MODEL_COUNT];
		VoxelModel models[SCENE_MODEL_COUNT];

		for (int index = 0; index < SCENE_MODEL_COUNT; ++index)
		{
			if (voxel::ImportVoxFile(sources[index].path, grids[index], palettes[index]) != Error::NONE)
			{
				SOLAR_LOG_ERR(CORE, "Failed to load {}", sources[index].path);
				return Error::INVALID_DATA;
			}

			models[index].grid = &grids[index];
			models[index].palette = &palettes[index];
			models[index].voxelSize = sources[index].voxelSize;
		}

		const Error uploadError = inout_renderer.SetVoxelModels(models, SCENE_MODEL_COUNT);

		if (uploadError != Error::NONE)
		{
			return uploadError;
		}

		sceneInstanceCount = 0;

		if (settings.showTestProps)
		{
			// The car park's test model, and a figure stood off the end of it for scale
			sceneInstances[sceneInstanceCount++] = { .position = { 0.0f, 0.0f, 0.0f }, .yaw = glm::radians(5.0f), .model = TEST_MODEL };
			sceneInstances[sceneInstanceCount++] = { .position = { -2.2f, 0.0f, -0.9f }, .yaw = glm::radians(20.0f), .model = CHARACTER };
			sceneInstances[sceneInstanceCount++] = { .position = { 2.2f, 0.0f, -1.0f }, .model = MENGER };
		}

		appliedShowTestProps = settings.showTestProps;

		return Error::NONE;
	}

	void DebugClient::StartBenchmark(bool in_quitAfter)
	{
		settingsBeforeBenchmark = settings;
		cameraBeforeBenchmark = camera;
		followedBeforeBenchmark = followPlayer;

		// The same scene and light every time, whatever the panel was left at, or two runs could not be compared
		settings = DebugSettings{};

		followPlayer = false;
		quitAfterBenchmark = in_quitAfter;
		camera = CameraPresets()[0].camera;
		benchmark.Start();
	}

	void DebugClient::SaveSettings()
	{
		// They are the benchmark's own until it finishes
		if (benchmark.IsRunning())
		{
			return;
		}

		const std::string text = WriteDebugSettings(settings);

		if (text != savedSettings)
		{
			SaveDebugSettings(text);

			// Recorded even if it could not be written, so a failure is reported once per change
			savedSettings = text;
		}
	}

	void DebugClient::UpdateSettings(float in_deltaTime)
	{
		if (resetRequested)
		{
			resetRequested = false;
			settings = DebugSettings{};
			SOLAR_LOG_INFO(CORE, "Every debug setting is back to its default");
		}

		sinceSettingsPoll += in_deltaTime;

		if (sinceSettingsPoll < settingsPollInterval)
		{
			return;
		}

		sinceSettingsPoll = 0.0f;

		// Saved once they have stopped changing, so a dragged slider or a turning camera is one write
		// rather than a stream of them
		const std::string text = WriteDebugSettings(settings);

		if (text == lastSeenSettings)
		{
			SaveSettings();
		}

		lastSeenSettings = text;
	}

	bool DebugClient::ConsumeRegenerateRequest()
	{
		const bool requested = regenerateRequested;
		regenerateRequested = false;

		return requested;
	}

	player::Input DebugClient::SamplePlayerInput()
	{
		// Counted whether or not it is used, so a press made while flying does not jump on return
		const bool jumpPressed = input::ConsumePresses(input::Key::SPACE) > 0;

		player::Input sampled;
		sampled.viewYaw = glm::radians(shownYaw);
		sampled.cursorOnBlock = cursorOnBlock;

		if (cursorOnBlock)
		{
			sampled.cursorPoint = cursorHit.point;
			sampled.cursorNormal = { static_cast<double>(cursorHit.normal[0]), static_cast<double>(cursorHit.normal[1]), static_cast<double>(cursorHit.normal[2]) };
		}

		if (followPlayer == false || benchmark.IsRunning() || input::IsUiCapturingKeyboard())
		{
			return sampled;
		}

		if (input::IsKeyDown(input::Key::W)) { sampled.forward += 1.0f; }
		if (input::IsKeyDown(input::Key::S)) { sampled.forward -= 1.0f; }
		if (input::IsKeyDown(input::Key::D)) { sampled.right += 1.0f; }
		if (input::IsKeyDown(input::Key::A)) { sampled.right -= 1.0f; }

		sampled.jump = jumpPressed || input::IsKeyDown(input::Key::SPACE);
		sampled.sprint = input::IsKeyDown(input::Key::LEFT_SHIFT);

		return sampled;
	}

	void DebugClient::UpdateDebugKeys()
	{
		// Typing "1" into a panel field used to toggle smooth normals as well. The latches are
		// still updated while a panel has the keyboard, so releasing a key over a text field does
		// not fire the toggle on the frame focus is lost. A running benchmark owns the camera and
		// the shading, so the keys are ignored then too
		const bool keyboardFree = input::IsUiCapturingKeyboard() == false && benchmark.IsRunning() == false;

		if (Pressed(input::Key::NUM_1, smoothNormalsKeyWasDown) && keyboardFree)
		{
			settings.shading.smoothNormals = !settings.shading.smoothNormals;
			SOLAR_LOG_INFO(RENDER, "Smooth normals {}", settings.shading.smoothNormals ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_2, shadowsKeyWasDown) && keyboardFree)
		{
			settings.shading.shadows = !settings.shading.shadows;
			SOLAR_LOG_INFO(RENDER, "Shadow rays {}", settings.shading.shadows ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_3, occlusionKeyWasDown) && keyboardFree)
		{
			settings.shading.ambientOcclusion = !settings.shading.ambientOcclusion;
			SOLAR_LOG_INFO(RENDER, "Ambient occlusion {}", settings.shading.ambientOcclusion ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_4, heatmapKeyWasDown) && keyboardFree)
		{
			using Heatmap = ShadingSettings::Heatmap;

			const int next = (static_cast<int>(settings.shading.heatmap) + 1) % static_cast<int>(Heatmap::COUNT_);
			settings.shading.heatmap = static_cast<Heatmap>(next);

			// clang-format off
			SOLAR_LOG_INFO(RENDER, "Heatmap {}",
				settings.shading.heatmap == Heatmap::STEPS ? "of traversal steps"
				: settings.shading.heatmap == Heatmap::VOXEL_READS ? "of voxel reads"
				: "off");
			// clang-format on
		}

		if (input::ConsumePresses(input::Key::F1) > 0 && keyboardFree)
		{
			isPanelVisible = !isPanelVisible;
		}

		if (input::ConsumePresses(input::Key::F) > 0 && keyboardFree)
		{
			followPlayer = !followPlayer;
			SOLAR_LOG_INFO(CORE, "{}", followPlayer ? "Following the player" : "Flying freely");
		}
	}

	void DebugClient::Update(Window& inout_window, Renderer& inout_renderer, const world::EntityStore& in_entities, const world::Terrain& in_terrain, const ModuleRuntime& in_modules, float in_deltaTime, float in_alpha)
	{
		if (startBenchmarkRequested)
		{
			startBenchmarkRequested = false;
			StartBenchmark(false);
		}

		UpdateDebugKeys();

		// Consumed every frame whoever uses it, so motion from before a drag or a look does not arrive as
		// a jump when one starts. It is reported with the cursor visible as well
		const Vec2 mouseDelta = input::ConsumeMouseDelta();
		const bool isLookingNow = UpdateLook(inout_window);

		if (benchmark.IsRunning())
		{
			benchmark.Update(in_deltaTime, settings.shading);

			if (benchmark.IsRunning() == false)
			{
				settings = settingsBeforeBenchmark;
				camera = cameraBeforeBenchmark;
				followPlayer = followedBeforeBenchmark;
			}
		}
		else if (followPlayer && player::GetControlled().IsValid())
		{
			UpdateFollowCamera(inout_window, mouseDelta, in_entities, in_deltaTime, in_alpha);
		}
		else
		{
			UpdateFlyCamera(isLookingNow ? mouseDelta : Vec2(0.0f), in_deltaTime);
		}

		// After the benchmark has had its turn, so its last frame cannot be mistaken for a change
		if (benchmark.IsRunning() == false)
		{
			UpdateSettings(in_deltaTime);
		}

		UpdateSeeThrough(in_entities, in_terrain, in_deltaTime, in_alpha);
		UpdateCursor(inout_window, in_terrain);
		UpdateSelection(inout_renderer);
		UpdateHotReload(inout_renderer, in_deltaTime);
		BuildInstances(in_entities, in_alpha);
		UpdateReadouts(in_entities, in_terrain, in_modules);

		inout_renderer.SetShadingSettings(settings.shading);
		inout_renderer.SetLightSettings(settings.lights);
		inout_renderer.SetAtmosphereSettings(settings.atmosphere);
		inout_renderer.SetPostSettings(settings.post);
		inout_renderer.SetSeeThrough(seeThrough.GetView());
	}

	void DebugClient::BuildInstances(const world::EntityStore& in_entities, float in_alpha)
	{
		instances.assign(sceneInstances, sceneInstances + sceneInstanceCount);

		in_entities.ForEachDrawn(in_alpha, [&](const world::Transform& in_transform, world::ModelId in_model)
		{
			const std::string_view name = in_entities.GetModelName(in_model);
			const auto named = std::find_if(std::begin(namedModels), std::end(namedModels), [&](const NamedModel& in_named)
			{
				return in_named.name == name;
			});

			if (named == std::end(namedModels))
			{
				if (std::find(unknownModels.begin(), unknownModels.end(), in_model) == unknownModels.end())
				{
					SOLAR_LOG_WARN(RENDER, "Nothing has loaded a model called {}, so entities using it are not drawn", name);
					unknownModels.push_back(in_model);
				}

				return;
			}

			// The renderer is still float and yaw only. Positions become relative to the camera once
			// the world is large enough for that to matter, which is where the doubles pay off
			instances.push_back({
				.position = Vec3(
					static_cast<float>(in_transform.position.x),
					static_cast<float>(in_transform.position.y),
					static_cast<float>(in_transform.position.z)
				),
				.yaw = in_transform.rotation.GetYaw(),
				.scale = in_transform.scale,
				.model = named->model,
			});
		});
	}

	bool DebugClient::UpdateLook(Window& inout_window)
	{
		// The fly camera looks while the right button is held, the follow camera while Alt is, with no
		// button needed. A look already underway continues regardless of what the UI thinks, because
		// relative mouse mode hides the cursor and ImGui's idea of where it is stops being meaningful. Only
		// starting one yields, which is what stops a right-drag on a panel or Alt typed into a field
		// grabbing the view
		const bool following = followPlayer && player::GetControlled().IsValid();
		const bool flyLook = following == false && input::IsMouseButtonDown(input::MouseButton::RIGHT) && (isLooking || input::IsUiCapturingMouse() == false);
		const bool followLook = following && input::IsKeyDown(input::Key::LEFT_ALT) && (isLooking || input::IsUiCapturingKeyboard() == false);
		const bool wantsLook = flyLook || followLook;

		if (wantsLook != isLooking)
		{
			isLooking = wantsLook;
			inout_window.SetRelativeMouseMode(isLooking);
		}

		return isLooking;
	}

	// A critically damped spring, which is the quickest way there without overshooting. Worked out exactly
	// for the time passed, so it moves the same at any frame rate and cannot blow up on a long frame
	void DebugClient::Slide::MoveTowards(const Vec2& in_target, float in_rate, float in_deltaTime)
	{
		const Vec2 away = offset - in_target;
		const Vec2 change = (speed + away * in_rate) * in_deltaTime;
		const float decay = std::exp(-in_rate * in_deltaTime);

		speed = (speed - change * in_rate) * decay;
		offset = in_target + (away + change) * decay;
	}

	Vec2 DebugClient::UpdateSlide(const Window& in_window, const DVec3& in_velocity, float in_deltaTime)
	{
		Vec2 ahead = { 0.0f, 0.0f };

		if (settings.follow.lookAhead)
		{
			const float yaw = glm::radians(shownYaw);
			const float x = static_cast<float>(in_velocity.x);
			const float z = static_cast<float>(in_velocity.z);

			ahead = Vec2(x * glm::cos(yaw) + z * glm::sin(yaw), x * glm::sin(yaw) - z * glm::cos(yaw)) / fullLookAheadSpeed;
			ahead *= settings.follow.lookAheadStrength / std::max(glm::length(ahead), 1.0f);
		}

		lookAhead.MoveTowards(ahead, lookAheadRate, in_deltaTime);

		int width = 0;
		int height = 0;
		in_window.GetSize(width, height);

		if (settings.follow.cursorLean == false || width <= 0 || height <= 0)
		{
			cursorLeanTarget = { 0.0f, 0.0f };
		}
		else if (isOrbiting == false && input::IsUiCapturingMouse() == false)
		{
			cursorLeanTarget = { 0.0f, 0.0f };

			if (input::IsCursorInWindow())
			{
				// From the middle, right and up, in halves of the window's height both ways
				const Vec2 cursor = input::GetCursorPosition();
				const Vec2 fromMiddle = Vec2(2.0f * cursor.x - static_cast<float>(width), static_cast<float>(height) - 2.0f * cursor.y) / static_cast<float>(height);
				const float reach = glm::length(fromMiddle);

				if (reach > cursorLeanDeadZone)
				{
					const float amount = std::min((reach - cursorLeanDeadZone) / (1.0f - cursorLeanDeadZone), 1.0f);
					cursorLeanTarget = fromMiddle * (amount * settings.follow.cursorLeanStrength / reach);
				}
			}
		}

		cursorLean.MoveTowards(cursorLeanTarget, cursorLeanRate, in_deltaTime);

		const Vec2 slide = lookAhead.offset + cursorLean.offset;

		return slide * (maxSlide / std::max(glm::length(slide), maxSlide));
	}

	void DebugClient::UpdateFollowCamera(const Window& in_window, const Vec2& in_mouseDelta, const world::EntityStore& in_entities, float in_deltaTime, float in_alpha)
	{
		const bool mouseFree = input::IsUiCapturingMouse() == false;
		const bool keyboardFree = input::IsUiCapturingKeyboard() == false;

		// Holding Alt turns the camera by moving the mouse or a finger on a trackpad, with the cursor hidden
		// (see UpdateLook). A middle drag does the same with the cursor showing
		const bool middleDrag = input::IsMouseButtonDown(input::MouseButton::MIDDLE) && (isOrbiting || mouseFree);
		const bool wantsOrbit = isLooking || middleDrag;

		if (wantsOrbit)
		{
			settings.follow.yawDegrees += glm::degrees(in_mouseDelta.x * lookSensitivity);
			settings.follow.pitchDegrees -= glm::degrees(in_mouseDelta.y * lookSensitivity);

			// Followed exactly while dragging, so the view stays under the hand
			shownYaw = settings.follow.yawDegrees;
			shownPitch = settings.follow.pitchDegrees;
		}

		isOrbiting = wantsOrbit;

		const float step = settings.follow.turnStepDegrees > 0.0f ? settings.follow.turnStepDegrees : 45.0f;

		// Counted whether or not the keyboard is free, so a press typed into a panel is not saved up. The
		// arrows are only ever looked at while held
		const int turnsRight = input::ConsumePresses(input::Key::E);
		const int turnsLeft = input::ConsumePresses(input::Key::Q);
		(void)input::ConsumePresses(input::Key::LEFT);
		(void)input::ConsumePresses(input::Key::RIGHT);
		(void)input::ConsumePresses(input::Key::UP);
		(void)input::ConsumePresses(input::Key::DOWN);

		float turn = 0.0f;
		float tilt = 0.0f;

		if (keyboardFree)
		{
			// Q and E jump a whole step, gliding there. Like the arrows, E swings the camera round to the
			// right of the player, which is a smaller yaw
			if (turnsRight != turnsLeft)
			{
				settings.follow.yawDegrees = SnapAngle(settings.follow.yawDegrees + step * static_cast<float>(turnsLeft - turnsRight), step, settings.follow.turnOffsetDegrees);
			}

			// Right swings the camera round to the right of the player, which turns the view left, and up
			// lifts the camera higher, so it looks down more steeply
			turn = (input::IsKeyDown(input::Key::LEFT) ? 1.0f : 0.0f) - (input::IsKeyDown(input::Key::RIGHT) ? 1.0f : 0.0f);
			tilt = (input::IsKeyDown(input::Key::DOWN) ? 1.0f : 0.0f) - (input::IsKeyDown(input::Key::UP) ? 1.0f : 0.0f);

			const float zoom = std::exp(zoomPerSecond * in_deltaTime);

			if (input::IsKeyDown(input::Key::Z)) { settings.follow.extent /= zoom; }
			if (input::IsKeyDown(input::Key::X)) { settings.follow.extent *= zoom; }
		}

		// The arrows move the view directly, both the angle asked for and the one shown, so there is no
		// easing to wait for and it stops exactly where they are let go
		const float response = 1.0f - std::exp(-keyResponse * in_deltaTime);
		keyTurnRate += (turn * keyTurnSpeed - keyTurnRate) * response;
		keyTiltRate += (tilt * keyTiltSpeed - keyTiltRate) * response;

		settings.follow.yawDegrees += keyTurnRate * in_deltaTime;
		shownYaw += keyTurnRate * in_deltaTime;
		settings.follow.pitchDegrees += keyTiltRate * in_deltaTime;
		shownPitch += keyTiltRate * in_deltaTime;

		// Read every frame so scrolling over a panel is not saved up for when the cursor leaves it
		const Vec2 scroll = input::ConsumeScroll();
		const float pinch = input::ConsumePinch();

		if (mouseFree)
		{
			settings.follow.extent *= std::exp(-scroll.y * zoomPerNotch);

			if (pinch > 0.0f)
			{
				settings.follow.extent /= pinch;
			}

			// A trackpad swipe sideways builds up until it is enough for one turn, so a little drift in a
			// vertical scroll never turns the camera
			sinceSidewaysScroll = scroll.x != 0.0f ? 0.0f : sinceSidewaysScroll + in_deltaTime;
			sidewaysScroll = sinceSidewaysScroll > sidewaysScrollTimeout ? 0.0f : sidewaysScroll + scroll.x;

			if (std::fabs(sidewaysScroll) >= scrollPerTurn)
			{
				settings.follow.yawDegrees = SnapAngle(settings.follow.yawDegrees + std::copysign(step, sidewaysScroll), step, settings.follow.turnOffsetDegrees);
				sidewaysScroll = 0.0f;
			}
		}

		settings.follow.extent = glm::clamp(settings.follow.extent, minFollowExtent, maxFollowExtent);
		settings.follow.pitchDegrees = glm::clamp(settings.follow.pitchDegrees, minFollowPitch, maxFollowPitch);
		shownPitch = glm::clamp(shownPitch, minFollowPitch, maxFollowPitch);
		settings.follow.fovYDegrees = glm::clamp(settings.follow.fovYDegrees, 1.0f, 90.0f);

		// Kept within a turn of zero, moving the shown yaw with it so nothing visibly jumps
		const float wrapped = std::remainder(settings.follow.yawDegrees, 360.0f);
		shownYaw += wrapped - settings.follow.yawDegrees;
		settings.follow.yawDegrees = wrapped;

		// A step from Q, E or a swipe glides there, by the same fraction per second at any frame rate, the
		// short way round
		const float easing = 1.0f - std::exp(-turnRate * in_deltaTime);
		shownYaw += std::remainder(settings.follow.yawDegrees - shownYaw, 360.0f) * easing;
		shownPitch += (settings.follow.pitchDegrees - shownPitch) * easing;

		world::Transform followed;

		if (in_entities.GetDrawnTransform(player::GetControlled(), in_alpha, followed) == false)
		{
			return;
		}

		const DVec3& position = followed.position;

		if (hasFollowHeight == false)
		{
			followHeight = position.y;
			hasFollowHeight = true;
		}

		followHeight += (position.y - followHeight) * (1.0 - std::exp(-followHeightRate * in_deltaTime));

		Vec3 target = {
			static_cast<float>(position.x),
			static_cast<float>(followHeight) + followTargetHeight,
			static_cast<float>(position.z),
		};

		// Slid along the ground. Seen at a slant, a metre away from the camera covers less of the screen than
		// a metre across it, so it goes further that way to look the same, up to twice as far
		const Vec2 slide = UpdateSlide(in_window, in_entities.GetCharacterState(player::GetControlled()).velocity, in_deltaTime) * settings.follow.extent;
		const float yaw = glm::radians(shownYaw);
		const float along = slide.y / std::max(glm::sin(glm::radians(-shownPitch)), 0.5f);

		target.x += glm::cos(yaw) * slide.x + glm::sin(yaw) * along;
		target.z += glm::sin(yaw) * slide.x - glm::cos(yaw) * along;

		const float distance = OrbitDistanceForExtent(settings.follow.extent, glm::radians(settings.follow.fovYDegrees));

		camera = MakeOrbitCamera(target, shownYaw, shownPitch, distance, settings.follow.fovYDegrees);
	}

	void DebugClient::UpdateFlyCamera(const Vec2& in_look, float in_deltaTime)
	{
		// Read so nothing builds up while flying to arrive when following again
		(void)input::ConsumeScroll();
		(void)input::ConsumePinch();
		(void)input::ConsumePresses(input::Key::Q);
		(void)input::ConsumePresses(input::Key::E);
		(void)input::ConsumePresses(input::Key::LEFT);
		(void)input::ConsumePresses(input::Key::RIGHT);
		(void)input::ConsumePresses(input::Key::UP);
		(void)input::ConsumePresses(input::Key::DOWN);

		camera.yaw += in_look.x * lookSensitivity;
		camera.pitch -= in_look.y * lookSensitivity;

		// At exactly +-90 degrees forward is parallel to world up and the cross product that
		// gives us right collapses to zero
		camera.pitch = glm::clamp(camera.pitch, minPitch, maxPitch);

		const CameraBasis basis = GetCameraBasis(camera);

		const float speed = input::IsKeyDown(input::Key::LEFT_SHIFT) ? fastFlySpeed : flySpeed;

		Vec3 move = { 0.0f, 0.0f, 0.0f };

		if (input::IsUiCapturingKeyboard() == false)
		{
			if (input::IsKeyDown(input::Key::W)) { move += basis.forward; }
			if (input::IsKeyDown(input::Key::S)) { move -= basis.forward; }
			if (input::IsKeyDown(input::Key::D)) { move += basis.right; }
			if (input::IsKeyDown(input::Key::A)) { move -= basis.right; }
			if (input::IsKeyDown(input::Key::E)) { move += basis.up; }
			if (input::IsKeyDown(input::Key::Q)) { move -= basis.up; }
		}

		// Normalising keeps diagonals the same speed as straight lines, and the zero check stops
		// us normalising a zero vector
		if (move != Vec3(0.0f))
		{
			camera.position += normalize(move) * speed * in_deltaTime;
		}
	}

	void DebugClient::UpdateSeeThrough(const world::EntityStore& in_entities, const world::Terrain& in_terrain, float in_deltaTime, float in_alpha)
	{
		world::Transform followed;

		// Flying and the benchmark show the world as it is
		if (settings.follow.seeThrough == false || followPlayer == false || benchmark.IsRunning()
			|| in_entities.GetDrawnTransform(player::GetControlled(), in_alpha, followed) == false)
		{
			seeThrough.Reset();
			return;
		}

		const DVec3 position = { camera.position.x, camera.position.y, camera.position.z };

		seeThrough.Update(in_terrain, followed.position, position, GetCameraBasis(camera), settings.follow.seeThroughOpacity, in_deltaTime);
	}

	void DebugClient::UpdateCursor(Window& inout_window, const world::Terrain& in_terrain)
	{
		cursorOnBlock = false;

		int width = 0;
		int height = 0;
		inout_window.GetSize(width, height);

		// Nothing under a panel, or under a cursor that is hidden for looking
		if (width <= 0 || height <= 0 || isLooking || input::IsUiCapturingMouse())
		{
			return;
		}

		// The ray through the cursor, built as the renderer builds a pixel's: across the view by the
		// field of view, scaled by the window's shape. The scene fills the whole window, so the window's
		// own size is the right one to measure the cursor against
		const Vec2 cursor = input::GetCursorPosition();
		const float aspect = static_cast<float>(width) / static_cast<float>(height);
		const float tanHalf = glm::tan(camera.fovY * 0.5f);
		const float ndcX = 2.0f * cursor.x / static_cast<float>(width) - 1.0f;
		const float ndcY = 1.0f - 2.0f * cursor.y / static_cast<float>(height);

		const CameraBasis basis = GetCameraBasis(camera);
		const Vec3 direction = basis.forward + basis.right * (ndcX * tanHalf * aspect) + basis.up * (ndcY * tanHalf);

		const DVec3 origin = { camera.position.x, camera.position.y, camera.position.z };

		cursorOnBlock = seeThrough.Raycast(in_terrain, origin, { direction.x, direction.y, direction.z }, cursorReach, cursorHit);
	}

	void DebugClient::UpdateReadouts(const world::EntityStore& in_entities, const world::Terrain& in_terrain, const ModuleRuntime& in_modules)
	{
		debugUi.isBenchmarking = benchmark.IsRunning();
		debugUi.instanceCount = GetInstanceCount();

		const world::Entity controlled = player::GetControlled();
		debugUi.hasPlayer = in_entities.IsAlive(controlled);

		if (debugUi.hasPlayer)
		{
			const world::CharacterState state = in_entities.GetCharacterState(controlled);

			debugUi.playerPosition = in_entities.GetTransform(controlled).position;
			debugUi.playerVelocity = state.velocity;
			debugUi.playerOnGround = state.onGround;
		}

		debugUi.cursorOnBlock = cursorOnBlock;

		if (cursorOnBlock)
		{
			const world::BlockEntry entry = in_terrain.GetBlock(cursorHit.block[0], cursorHit.block[1], cursorHit.block[2]);
			cursorBlockName = in_terrain.GetBlockTypeName(world::BlockTypeOf(entry));

			std::copy(std::begin(cursorHit.block), std::end(cursorHit.block), std::begin(debugUi.cursorBlock));
			debugUi.cursorBlockName = cursorBlockName.c_str();
			debugUi.cursorDistance = cursorHit.distance;
		}

		debugUi.seed = in_terrain.GetSeed();
		debugUi.chunkCount = 0;
		in_terrain.ForEachChunk([this](const world::ChunkCoord&, const world::Chunk&)
		{
			++debugUi.chunkCount;
		});
		debugUi.terrainMin[0] = streamingStatus.min.x;
		debugUi.terrainMin[1] = streamingStatus.min.y;
		debugUi.terrainMin[2] = streamingStatus.min.z;
		debugUi.terrainSize[0] = streamingStatus.size.x;
		debugUi.terrainSize[1] = streamingStatus.size.y;
		debugUi.terrainSize[2] = streamingStatus.size.z;
		debugUi.pendingChunks = streamingStatus.pending;
		debugUi.lastFillMilliseconds = streamingStatus.lastFillMilliseconds;
		debugUi.entityCount = in_entities.GetAliveCount();

		moduleReadouts.resize(static_cast<size_t>(in_modules.GetModuleCount()));

		for (int index = 0; index < in_modules.GetModuleCount(); ++index)
		{
			const ModuleRuntime::ModuleStatus status = in_modules.GetModuleStatus(index);

			// The runtime keeps the name for as long as it exists, and it is loaded with a C string
			moduleReadouts[static_cast<size_t>(index)] = { .name = status.name.data(), .isRunning = status.isRunning, .buildCount = status.buildCount };
		}

		debugUi.modules = moduleReadouts.data();
		debugUi.moduleCount = static_cast<int>(moduleReadouts.size());
	}

	void DebugClient::UpdateHotReload(Renderer& inout_renderer, float in_deltaTime)
	{
		sinceLastPoll += in_deltaTime;

		if (sinceLastPoll < hotReloadInterval)
		{
			return;
		}

		sinceLastPoll = 0.0f;

		bool changed = false;

		for (int index = 0; index < watchedCount; ++index)
		{
			WatchedModel& model = watched[index];

			int64_t time = 0;

			if (filesystem::GetModifiedTime(model.path, time) != Error::NONE)
			{
				continue;
			}

			// Reloaded only once a changed file has stopped changing. A save is not atomic, so
			// acting on the first poll that notices one risks reading a half written file
			if (time != model.loadedTime && time == model.lastSeenTime)
			{
				changed = true;
			}

			model.lastSeenTime = time;
		}

		if (changed == false)
		{
			return;
		}

		SOLAR_LOG_INFO(CORE, "A model changed on disk, reloading the scene");

		// LoadScene rewrites the watch list before it reads anything, so a file that fails to
		// parse is reported once and then left alone until it is saved again. Nothing is uploaded
		// unless every model imported, so a bad save leaves the scene exactly as it was
		(void)LoadScene(inout_renderer);
	}

	void DebugClient::UpdateSelection(Renderer& inout_renderer)
	{
		settings.modelIndex = glm::clamp(settings.modelIndex, 0, modelCount - 1);

		const bool modelChanged = settings.modelIndex != appliedModelIndex;
		const bool shownChanged = settings.showTestProps != appliedShowTestProps;

		if (modelChanged == false && shownChanged == false)
		{
			return;
		}

		if (LoadScene(inout_renderer) == Error::NONE)
		{
			appliedModelIndex = settings.modelIndex;
		}
		else
		{
			settings.modelIndex = appliedModelIndex;
			settings.showTestProps = appliedShowTestProps;
		}
	}
}
