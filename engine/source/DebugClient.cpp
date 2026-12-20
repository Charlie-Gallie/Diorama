#include "DebugClient.hpp"

#include "Player.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Input.hpp"
#include "solar/platform/Window.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/voxel/VoxImport.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <string>
#include <string_view>

namespace solar
{
	namespace
	{
		// Radians per pixel of mouse motion
		constexpr float lookSensitivity = 0.0025f;

		constexpr float minPitch = glm::radians(-89.9f);
		constexpr float maxPitch = glm::radians(89.9f);

		// Metres per second. World units are metres now, so these need no conversion
		constexpr float walkSpeed = 4.0f;
		constexpr float fastSpeed = 16.0f;

		// Roughly chest height on the subject, which is what the presets look at
		constexpr Vec3 sceneTarget = { 0.0f, 0.9f, 0.0f };

		// The follow camera looks at the player's chest too
		constexpr float followTargetHeight = 0.9f;

		// Q and E zoom the follow camera between these, in metres of height in view, at this rate
		// per second as a fraction of the current extent
		constexpr float minFollowExtent = 4.0f;
		constexpr float maxFollowExtent = 40.0f;
		constexpr float followZoomRate = 1.5f;

		// Kept between looking nearly straight down and nearly level
		constexpr float minFollowPitch = -85.0f;
		constexpr float maxFollowPitch = -5.0f;

		// How quickly the camera's height catches up with the player's, per second. Fast enough to keep
		// up with a jump, slow enough to turn a step up into a short glide
		constexpr float followHeightRate = 10.0f;

		constexpr float figureVoxelSize = 1.0f / 40.0f;
		constexpr const char* figurePath = "assets/models/test/character_preview.vox";

		// Debug blocks of a known size, kept in the scene because a shape that is corners and
		// holes at several scales at once is where shading problems show up first.
		//
		// Uploaded once as a 1 m cube. One voxel per Menger cell means iteration 3 is 27 across
		// whatever it fills, so it is 27 voxels per metre here and 54 for the half-size one the sponge
		// module spawns
		constexpr const char* mengerPath = "assets/models/test/menger_3.vox";
		constexpr float mengerVoxelSize = 1.0f / 27.0f;

		// How often the model files are checked for having been written. Often enough to feel
		// immediate, rarely enough that the cost of asking the OS never matters
		constexpr float hotReloadInterval = 0.25f;

		// A mock-up of the block world design: a 6 m patch of 0.5 m terrain blocks whose voxel
		// content is at the world density, with a hut, a tree, a path and a mound. Here to judge
		// the design, not to stay
		constexpr const char* patchPath = "assets/models/test/worldpatch.vox";
		constexpr float patchVoxelSize = 1.0f / 40.0f;

		// Its flat ground sits 1.5 m above the model's base, so this drops that onto y = 0
		constexpr float patchBase = -1.5f;

		// Plain ground either side of it. A .vox axis stops at 6.4 m, so filling a view means
		// instancing, and three variants turned a quarter at a time is what stops the repeat being
		// obvious - shared block content hashes on position inside its own model, so every copy of
		// one tile is identical
		constexpr const char* tilePaths[3] = {
			"assets/models/test/ground_0.vox",
			"assets/models/test/ground_1.vox",
			"assets/models/test/ground_2.vox"
		};

		constexpr float tileSize = 6.0f;
		constexpr float tileBase = -0.5f;
		constexpr int tileReach = 2;
		constexpr int tileCount = (2 * tileReach + 1) * (2 * tileReach + 1);

		// The outline of one 16 m terrain chunk, to judge its size by eye. Built at 10 voxels per
		// metre because a .vox axis cannot hold 640
		constexpr const char* chunkPath = "assets/models/test/chunk_16m.vox";
		constexpr float chunkVoxelSize = 1.0f / 10.0f;

		// The block types the test ground uses, each drawn from the four variants generate_worldpatch.py
		// writes into game/base/blocks. A stand-in for the base package registering its own blocks
		constexpr const char* testBlockNames[] = { "grass", "dirt", "stone", "path", "wood", "leaf", "rock" };
		constexpr int testBlockVariants = 4;

		// Which chunks the renderer holds, as the lowest corner of a box of 8 by 4 by 8. Centred on the
		// origin, so the ground runs 64 m out each way and from 32 m below to 32 m above
		constexpr IVec3 terrainRegionMin = { -4, -2, -4 };
		constexpr IVec3 terrainRegionSize = { 8, 4, 8 };

		// Everything here is hard coded because there is no scene description yet, which is the
		// point at which these stop being lists. There are fewer models than instances because
		// the two sponges share one
		constexpr int sceneModelCount = 8;

		// What an entity's model name means here, as an index into the models LoadScene uploads. A
		// stand-in for a model registry, which arrives once packages carry their own assets
		struct NamedModel
		{
			std::string_view name;
			int model;
		};

		constexpr NamedModel namedModels[] = {
			{ "base:figure", 1 },
			{ "base:menger", 2 },
		};

		// A 5 by 5 of ground with the detailed patch taking the middle, then the three props.
		// What the scene asks for, not what it gets - the placement is bounded by
		// maxInstances and reports if it had to drop any
		constexpr int sceneInstancesWanted = 29;

		constexpr int cameraPresetCount = 6;
		constexpr int modelCount = 2;

		// Both models offer the same four now. The car also had a 50 voxel version, built so the
		// step past 40 could be judged rather than argued about - that question is settled and it
		// is no longer loaded. The file is still in assets if it is ever wanted again
		constexpr int maxDensityCount = 4;

		constexpr const char* modelNames[modelCount] = { "Shapes", "Car" };
		constexpr int densityCounts[modelCount] = { 4, 4 };

		constexpr const char* densityNames[modelCount][maxDensityCount] = {
			{ "40", "30", "20", "10" },
			{ "40", "30", "20", "10" }
		};

		// The same numbers again as values, because voxel size is what the renderer needs and a
		// label is what the panel needs
		constexpr int densityValues[modelCount][maxDensityCount] = {
			{ 40, 30, 20, 10 },
			{ 40, 30, 20, 10 }
		};

		constexpr const char* modelPaths[modelCount][maxDensityCount] = {
			{
				"assets/models/test/density_40.vox",
				"assets/models/test/density_30.vox",
				"assets/models/test/density_20.vox",
				"assets/models/test/density_10.vox",
			},
			{
				"assets/models/test/car_40.vox",
				"assets/models/test/car_30.vox",
				"assets/models/test/car_20.vox",
				"assets/models/test/car_10.vox",
			},
		};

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

		bool SameCamera(const Camera& in_a, const Camera& in_b)
		{
			return in_a.position == in_b.position && in_a.yaw == in_b.yaw && in_a.pitch == in_b.pitch && in_a.fovY == in_b.fovY;
		}

		// Latched, so holding a key toggles once rather than once a frame
		bool Pressed(input::Key in_key, bool& inout_wasDown)
		{
			const bool down = input::IsKeyDown(in_key);
			const bool pressed = down && inout_wasDown == false;

			inout_wasDown = down;

			return pressed;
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
		camera = CameraPresets()[0].camera;

		debugUi.camera = &camera;
		debugUi.shading = &shading;
		debugUi.lights = &lights;
		debugUi.atmosphere = &atmosphere;
		debugUi.modelIndex = &modelIndex;
		debugUi.densityIndex = &densityIndex;
		debugUi.cameraPresets = CameraPresets();
		debugUi.cameraPresetCount = cameraPresetCount;
		debugUi.modelNames = modelNames;
		debugUi.modelCount = modelCount;

		// Loaded here rather than on the first Update, so a missing asset fails at startup with a
		// clear message instead of giving us a black first frame
		const Error loadError = LoadScene(inout_renderer);

		if (loadError != Error::NONE)
		{
			return loadError;
		}

		appliedModelIndex = modelIndex;
		appliedDensityIndex = densityIndex;

		return LoadTerrain(inout_renderer, inout_terrain);
	}

	Error DebugClient::LoadTerrain(Renderer& inout_renderer, world::Terrain& inout_terrain)
	{
		constexpr int typeCount = static_cast<int>(std::size(testBlockNames));
		constexpr int patternCount = typeCount * testBlockVariants;

		std::vector<voxel::VoxelGrid> grids(patternCount);
		std::vector<voxel::Palette> palettes(patternCount);
		std::vector<BlockPattern> patterns(patternCount);
		std::vector<world::BlockType> types(typeCount);

		for (int type = 0; type < typeCount; ++type)
		{
			types[type] = inout_terrain.RegisterBlockType(std::string("base:") + testBlockNames[type]);

			for (int variant = 0; variant < testBlockVariants; ++variant)
			{
				const int index = type * testBlockVariants + variant;
				const std::string path = std::string("game/base/blocks/") + testBlockNames[type] + "_" + std::to_string(variant) + ".vox";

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
			looks[types[type]] = { type * testBlockVariants, testBlockVariants };
		}

		const Error patternError = inout_renderer.SetBlockPatterns(patterns.data(), patternCount, looks.data(), static_cast<int>(looks.size()));

		if (patternError != Error::NONE)
		{
			return patternError;
		}

		inout_renderer.SetTerrainRegion(terrainRegionMin);

		return Error::NONE;
	}

	DebugClient::TerrainRegion DebugClient::GetTerrainRegion() const
	{
		return {
			.min = { terrainRegionMin.x, terrainRegionMin.y, terrainRegionMin.z },
			.size = { terrainRegionSize.x, terrainRegionSize.y, terrainRegionSize.z },
		};
	}

	Error DebugClient::UploadTerrain(Renderer& inout_renderer, const world::Terrain& in_terrain)
	{
		// A chunk the terrain does not hold is air, and is sent as air so that whatever the renderer had
		// there before goes
		static const std::array<world::BlockEntry, world::chunkBlockCount> air{};

		std::vector<TerrainChunk> chunks;
		int solidCount = 0;

		for (int z = 0; z < terrainRegionSize.z; ++z)
		{
			for (int y = 0; y < terrainRegionSize.y; ++y)
			{
				for (int x = 0; x < terrainRegionSize.x; ++x)
				{
					const IVec3 coord = terrainRegionMin + IVec3(x, y, z);
					const world::Chunk* chunk = in_terrain.FindChunk({ coord.x, coord.y, coord.z });

					solidCount += chunk != nullptr ? 1 : 0;
					chunks.push_back({ .coord = coord, .blocks = chunk != nullptr ? chunk->blocks.data() : air.data() });
				}
			}
		}

		SOLAR_LOG_INFO(WORLD, "Terrain is {} chunks with blocks in them, of {} in view", solidCount, chunks.size());

		return inout_renderer.SetTerrainChunks(chunks.data(), static_cast<int>(chunks.size()));
	}

	Error DebugClient::LoadScene(Renderer& inout_renderer)
	{
		// A .vox file says nothing about how big a voxel is, so every density here comes from the
		// code rather than from the data
		const struct
		{
			const char* path;
			float voxelSize;
		} sources[sceneModelCount] = {
			{ modelPaths[modelIndex][densityIndex], 1.0f / densityValues[modelIndex][densityIndex] },
			{ figurePath, figureVoxelSize },
			{ mengerPath, mengerVoxelSize },
			{ patchPath, patchVoxelSize },
			{ tilePaths[0], patchVoxelSize },
			{ tilePaths[1], patchVoxelSize },
			{ tilePaths[2], patchVoxelSize },
			{ chunkPath, chunkVoxelSize }
		};

		// Recorded before anything is read rather than after, so a file that fails to parse is not
		// retried on every poll until it changes again
		for (int index = 0; index < sceneModelCount; ++index)
		{
			watched[index].path = sources[index].path;
			watched[index].loadedTime = 0;

			// A missing file is about to be reported by the import anyway
			(void)filesystem::GetModifiedTime(sources[index].path, watched[index].loadedTime);

			watched[index].lastSeenTime = watched[index].loadedTime;
		}

		watchedCount = sceneModelCount;

		// The grids have to outlive the upload, so they stay in scope until it has happened
		voxel::VoxelGrid grids[sceneModelCount];
		voxel::Palette palettes[sceneModelCount];
		VoxelModel models[sceneModelCount];

		for (int index = 0; index < sceneModelCount; ++index)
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

		const Error uploadError = inout_renderer.SetVoxelModels(models, sceneModelCount);

		if (uploadError != Error::NONE)
		{
			return uploadError;
		}

		// Ground first, then everything standing on it. Positions are hand placed against the
		// patch rather than derived, because the patch is a fixed mock-up and not a real scene
		int next = 0;

		// Every placement goes through this, so changing tileReach can only drop instances rather
		// than write past the array. The count then comes from what was actually placed instead of
		// from a constant that has to be kept in step by hand
		const auto place = [this, &next](const VoxelInstance& in_instance)
		{
			if (next < maxInstances)
			{
				sceneInstances[next++] = in_instance;
			}
		};

		for (int gz = -tileReach; gz <= tileReach; ++gz)
		{
			for (int gx = -tileReach; gx <= tileReach; ++gx)
			{
				if (placeMockGround == false)
				{
					continue;
				}

				if (gx == 0 && gz == 0)
				{
					place({ .position = { 0.0f, patchBase, 0.0f }, .model = 3 });
					continue;
				}

				// Scattered rather than regular, so the trees and outcrops do not land on a grid
				const int scatter = (gx * 7 + gz * 13 + 64) % 11;
				const int tile = scatter < 2 ? 2 : (scatter < 5 ? 1 : 0);

				place({
					.position = { gx * tileSize, tileBase, gz * tileSize },
					.yaw = glm::radians(90.0f * (scatter % 4)),
					.model = 4 + tile,
				});
			}
		}

		// On the path, which runs across the middle of the patch
		place({ .position = { 0.0f, 0.0f, 0.0f }, .yaw = glm::radians(5.0f), .model = 0 });

		// Stood off the end of the car, between it and the hut
		place({
			.position = { -2.2f, 0.0f, -0.9f },
			.yaw = glm::radians(20.0f),
			.model = 1,
		});

		place({ .position = { 2.2f, 0.0f, -1.0f }, .model = 2 });

		// Around chunk (0, 0, 0), which runs from the origin to 16 m on each axis
		place({ .position = { 8.0f, 0.0f, 8.0f }, .model = 7 });

		sceneInstanceCount = next;

		// Without the mock ground the scene wants fewer than it says, so only counts with it
		const int wanted = placeMockGround ? sceneInstancesWanted : sceneInstancesWanted - tileCount;

		if (next < wanted)
		{
			SOLAR_LOG_WARN(
				RENDER,
				"The scene wanted {} instances but only {} fit, so some of it is missing",
				wanted, next
			);
		}

		return Error::NONE;
	}

	void DebugClient::StartBenchmark()
	{
		followPlayer = false;
		camera = CameraPresets()[0].camera;
		benchmark.Start();
	}

	world::CharacterCommand DebugClient::SamplePlayerCommand()
	{
		// Counted whether or not it is used, so a press made while flying does not jump on return
		const bool jumpPressed = input::ConsumePresses(input::Key::SPACE) > 0;

		if (followPlayer == false || benchmark.IsRunning() || input::IsUiCapturingKeyboard())
		{
			return {};
		}

		// Forward is wherever the camera faces, flattened onto the ground
		const float yaw = glm::radians(followYaw);
		const double forwardX = glm::sin(yaw);
		const double forwardZ = -glm::cos(yaw);

		double ahead = 0.0;
		double across = 0.0;

		if (input::IsKeyDown(input::Key::W)) { ahead += 1.0; }
		if (input::IsKeyDown(input::Key::S)) { ahead -= 1.0; }
		if (input::IsKeyDown(input::Key::D)) { across += 1.0; }
		if (input::IsKeyDown(input::Key::A)) { across -= 1.0; }

		// Right is forward turned a quarter clockwise seen from above
		world::CharacterCommand command;
		command.moveX = forwardX * ahead - forwardZ * across;
		command.moveZ = forwardZ * ahead + forwardX * across;
		command.jump = jumpPressed || input::IsKeyDown(input::Key::SPACE);
		command.sprint = input::IsKeyDown(input::Key::LEFT_SHIFT);

		return command;
	}

	void DebugClient::Update(Window& inout_window, Renderer& inout_renderer, const world::EntityStore& in_entities, const Player& in_player, float in_deltaTime, float in_alpha)
	{
		// Typing "1" into a panel field used to toggle smooth normals as well. The latches are
		// still updated while a panel has the keyboard, so releasing a key over a text field does
		// not fire the toggle on the frame focus is lost. A running benchmark owns the camera and
		// the shading, so the keys are ignored then too
		const bool keyboardFree = input::IsUiCapturingKeyboard() == false && benchmark.IsRunning() == false;

		if (Pressed(input::Key::NUM_1, smoothNormalsKeyWasDown) && keyboardFree)
		{
			shading.smoothNormals = !shading.smoothNormals;
			SOLAR_LOG_INFO(RENDER, "Smooth normals {}", shading.smoothNormals ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_2, shadowsKeyWasDown) && keyboardFree)
		{
			shading.shadows = !shading.shadows;
			SOLAR_LOG_INFO(RENDER, "Shadow rays {}", shading.shadows ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_3, occlusionKeyWasDown) && keyboardFree)
		{
			shading.ambientOcclusion = !shading.ambientOcclusion;
			SOLAR_LOG_INFO(RENDER, "Ambient occlusion {}", shading.ambientOcclusion ? "on" : "off");
		}

		if (Pressed(input::Key::NUM_4, heatmapKeyWasDown) && keyboardFree)
		{
			using Heatmap = ShadingSettings::Heatmap;

			const int next = (static_cast<int>(shading.heatmap) + 1) % static_cast<int>(Heatmap::COUNT_);
			shading.heatmap = static_cast<Heatmap>(next);

			// clang-format off
			SOLAR_LOG_INFO(RENDER, "Heatmap {}",
				shading.heatmap == Heatmap::STEPS ? "of traversal steps"
				: shading.heatmap == Heatmap::VOXEL_READS ? "of voxel reads"
				: "off");
			// clang-format on
		}

		if (keyboardFree)
		{
			// Presets do not need latching because holding the key just keeps reapplying the same
			// camera. The rest are panel only
			if (input::IsKeyDown(input::Key::NUM_5)) { camera = CameraPresets()[0].camera; }
			if (input::IsKeyDown(input::Key::NUM_6)) { camera = CameraPresets()[1].camera; }

			// The same model resampled at several densities, so switching between them changes
			// voxels per metre and nothing else
			if (input::IsKeyDown(input::Key::NUM_7)) { densityIndex = 0; }
			if (input::IsKeyDown(input::Key::NUM_8)) { densityIndex = 1; }
			if (input::IsKeyDown(input::Key::NUM_9)) { densityIndex = 2; }
			if (input::IsKeyDown(input::Key::NUM_0)) { densityIndex = 3; }
		}

		if (input::ConsumePresses(input::Key::F) > 0 && keyboardFree)
		{
			followPlayer = !followPlayer;
			SOLAR_LOG_INFO(CORE, "{}", followPlayer ? "Following the player" : "Flying freely");
		}

		// A preset or an edit from the panel changed the camera since the follow camera set it, which
		// can only mean someone wants to look from there
		if (followPlayer && hasFollowHeight && SameCamera(camera, followedCamera) == false)
		{
			followPlayer = false;
		}

		const Vec2 look = UpdateLook(inout_window);

		if (benchmark.IsRunning())
		{
			benchmark.Update(in_deltaTime, shading);
		}
		else if (followPlayer && in_player.IsSpawned())
		{
			UpdateFollowCamera(look, in_player, in_deltaTime, in_alpha);
		}
		else
		{
			UpdateFlyCamera(look, in_deltaTime);
		}

		UpdateSelection(inout_renderer);
		UpdateHotReload(inout_renderer, in_deltaTime);
		BuildInstances(in_entities, in_alpha);

		inout_renderer.SetShadingSettings(shading);
		inout_renderer.SetLightSettings(lights);
		inout_renderer.SetAtmosphereSettings(atmosphere);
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
	Vec2 DebugClient::UpdateLook(Window& inout_window)
	{
		// A look already underway continues regardless of what the UI thinks, because relative
		// mouse mode hides the cursor and ImGui's idea of where it is stops being meaningful.
		// Only starting one yields, which is what stops a right-drag on a panel grabbing the view
		const bool wantsLook = input::IsMouseButtonDown(input::MouseButton::RIGHT) && (isLooking || input::IsUiCapturingMouse() == false);

		if (wantsLook != isLooking)
		{
			isLooking = wantsLook;
			inout_window.SetRelativeMouseMode(isLooking);
		}

		// Consumed every frame whether we're looking or not, so motion from while the button was
		// up doesn't arrive as a jump when it goes down
		const Vec2 mouseDelta = input::ConsumeMouseDelta();

		return isLooking ? mouseDelta : Vec2(0.0f);
	}

	void DebugClient::UpdateFollowCamera(const Vec2& in_look, const Player& in_player, float in_deltaTime, float in_alpha)
	{
		followYaw += glm::degrees(in_look.x * lookSensitivity);
		followPitch = glm::clamp(followPitch - glm::degrees(in_look.y * lookSensitivity), minFollowPitch, maxFollowPitch);

		if (input::IsUiCapturingKeyboard() == false)
		{
			const float zoom = std::exp(followZoomRate * in_deltaTime);

			if (input::IsKeyDown(input::Key::Q)) { followExtent *= zoom; }
			if (input::IsKeyDown(input::Key::E)) { followExtent /= zoom; }

			followExtent = glm::clamp(followExtent, minFollowExtent, maxFollowExtent);
		}

		const DVec3 position = in_player.GetDrawnPosition(in_alpha);

		// Eased by the same fraction per second at any frame rate
		if (hasFollowHeight == false)
		{
			followHeight = position.y;
			hasFollowHeight = true;
		}

		followHeight += (position.y - followHeight) * (1.0 - std::exp(-followHeightRate * in_deltaTime));

		const Vec3 target = {
			static_cast<float>(position.x),
			static_cast<float>(followHeight) + followTargetHeight,
			static_cast<float>(position.z),
		};

		const float distance = OrbitDistanceForExtent(followExtent, camera.fovY);

		camera = MakeOrbitCamera(target, followYaw, followPitch, distance, glm::degrees(camera.fovY));
		followedCamera = camera;
	}

	void DebugClient::UpdateFlyCamera(const Vec2& in_look, float in_deltaTime)
	{
		camera.yaw += in_look.x * lookSensitivity;
		camera.pitch -= in_look.y * lookSensitivity;

		// At exactly +-90 degrees forward is parallel to world up and the cross product that
		// gives us right collapses to zero
		camera.pitch = glm::clamp(camera.pitch, minPitch, maxPitch);

		const CameraBasis basis = GetCameraBasis(camera);

		const float speed = input::IsKeyDown(input::Key::LEFT_SHIFT)
			? fastSpeed
			: walkSpeed;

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
		// Models do not all offer the same densities, so the panel is told which list applies
		// before it draws and the index is kept inside it
		debugUi.densityNames = densityNames[modelIndex];
		debugUi.densityCount = densityCounts[modelIndex];

		densityIndex = glm::clamp(densityIndex, 0, densityCounts[modelIndex] - 1);
		debugUi.density = static_cast<float>(densityValues[modelIndex][densityIndex]);

		if (modelIndex == appliedModelIndex && densityIndex == appliedDensityIndex)
		{
			return;
		}

		if (LoadScene(inout_renderer) == Error::NONE)
		{
			appliedModelIndex = modelIndex;
			appliedDensityIndex = densityIndex;

			SOLAR_LOG_INFO(
				RENDER,
				"{} at {} voxels per metre",
				modelNames[modelIndex], densityNames[modelIndex][densityIndex]
			);
		}
		else
		{
			modelIndex = appliedModelIndex;
			densityIndex = appliedDensityIndex;
		}
	}
}
