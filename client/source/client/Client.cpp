#include "client/Client.hpp"

#include "modules/ModuleRuntime.hpp"
#include "packages/BlockFile.hpp"
#include "server/Server.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/platform/Input.hpp"
#include "solar/platform/Window.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/text/Format.hpp"
#include "solar/voxel/VoxImport.hpp"
#include "world/CallContext.hpp"
#include "world/ChunkPacking.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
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

// Roughly chest height on a person, which is what the presets look at
constexpr Vec3 sceneTarget = { 0.0f, 0.9f, 0.0f };

// What hides a room is judged from at least this steep, as from lower down everything hides everything
constexpr float shallowestSight = -15.0f;

// How far the cursor looks for a block
constexpr double cursorReach = 200.0;

// Flying, the terrain is streamed around what the middle of the view rests on within this reach,
// or around a point this far ahead when it rests on nothing
constexpr double flyFocusReach = 200.0;
constexpr double flyFocusAhead = 40.0;

// How far that moves before the server is told, in metres
constexpr double watchStep = 1.0;

double Distance(const DVec3& in_a, const DVec3& in_b)
{
	const DVec3 between = in_b - in_a;
	return std::hypot(between.x, between.y, between.z);
}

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

	// Whether the cursor can select it, rather than whatever is behind it.
	bool isSelectable = true;
};

constexpr NamedModel namedModels[] = {
	{ "base:character", CHARACTER },
	{ "base:menger", MENGER },
	{ "base:block_outline", BLOCK_OUTLINE, false },
};

// Returns null if no loaded model has the name.
const NamedModel* FindNamedModel(std::string_view in_name)
{
	const auto hasName = [in_name](const NamedModel& in_named)
	{
		return in_named.name == in_name;
	};

	const auto* const found = std::find_if(std::begin(namedModels), std::end(namedModels), hasName);

	return found != std::end(namedModels) ? found : nullptr;
}

// Returns how far along a ray it enters the box of a model, or nothing if that is not within reach.
// The distance is 0 if the ray starts inside.
std::optional<double> TryIntersectModel(
	const DVec3& in_origin,
	const DVec3& in_direction,
	const world::Transform& in_transform,
	const Vec3& in_extentMeters,
	double in_reachMeters
)
{
	constexpr int axisCount = 3;
	constexpr int upAxis = 1;
	const double sine = std::sin(in_transform.rotation.GetYaw());
	const double cosine = std::cos(in_transform.rotation.GetYaw());

	// Undoes the yaw of the model, which aligns its box with the axes.
	const auto turnBack = [sine, cosine](const DVec3& in_vector)
	{
		return std::array{
			cosine * in_vector.x - sine * in_vector.z,
			in_vector.y,
			sine * in_vector.x + cosine * in_vector.z,
		};
	};

	const std::array<double, axisCount> origin = turnBack(in_origin - in_transform.position);
	const std::array<double, axisCount> direction = turnBack(in_direction);
	double enter = 0.0;
	double leave = in_reachMeters;

	for (int axis = 0; axis < axisCount; ++axis)
	{
		// The position of a model is the center of its base.
		const double low = axis == upAxis ? 0.0 : -0.5 * in_extentMeters[axis];
		const double high = low + in_extentMeters[axis];
		const double first = (low - origin[axis]) / direction[axis];
		const double second = (high - origin[axis]) / direction[axis];

		enter = std::max(enter, std::min(first, second));
		leave = std::min(leave, std::max(first, second));
	}

	return enter < leave ? std::optional(enter) : std::nullopt;
}

// How often the model files are checked for having been written. Often enough to feel
// immediate, rarely enough that the cost of asking the OS never matters
constexpr float hotReloadInterval = 0.25f;

constexpr std::chrono::milliseconds pingInterval{ 500 };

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

Error Client::Initialize(const WindowOptions& in_window, DebugUiCallback in_debugUi)
{
	if (const Error error = window.Construct(in_window.title, in_window.width, in_window.height, in_window.isMaximised); error != Error::NONE)
	{
		SOLAR_LOG_ERR(PLATFORM, "Failed to initialize window");
		return error;
	}

	// A minimised window has no surface to build a swapchain from, and claiming it for the GPU
	// then reports success without the claim sticking
	if (window.WaitUntilRestored() == false)
	{
		wasClosed = true;
		return Error::NONE;
	}

	if (const Error error = renderer.Initialize(window, in_debugUi); error != Error::NONE)
	{
		SOLAR_LOG_ERR(RENDER, "Failed to initialize renderer");
		return error;
	}

	// Whatever the file says, only what this build has can be chosen
	LoadDebugSettings(settings);
	settings.modelIndex = glm::clamp(settings.modelIndex, 0, modelCount - 1);
	savedSettings = WriteDebugSettings(settings);
	lastSeenSettings = savedSettings;

	camera = CameraPresets()[0].camera;
	shownYaw = settings.follow.yawDegrees;
	steering.SetView(shownYaw);
	followCamera.Reset(settings.follow);

	AddCommands();

	debugUi.isPanelVisible = &isPanelVisible;
	debugUi.console = &console;
	debugUi.consoleSettings = &settings.console;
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

	return Error::NONE;
}

Error Client::Join(const Server& in_server, net::Connection& inout_connection, net::FakeConditions& inout_conditions)
{
	server = &in_server;

	// Loaded here rather than on the first frame, so a missing asset fails at startup with a
	// clear message instead of giving us a black first frame
	if (const Error error = LoadScene(); error != Error::NONE)
	{
		return error;
	}

	appliedModelIndex = settings.modelIndex;

	debugUi.fakeConditions = &inout_conditions;

	connection.Connect(inout_connection);
	const IVec3 view = Renderer::GetTerrainRegionSize();
	connection.Send(net::Join{ .viewSize = { view.x, view.y, view.z } });

	return Error::NONE;
}

void Client::ReadMessages()
{
	net::ToClient message;

	while (hasLostServer == false && connection.Receive(message))
	{
		std::visit([this](const auto& in_message)
		{
			Handle(in_message);
		}, message);
	}

	if (connection.IsOpen() == false && hasLostServer == false)
	{
		SOLAR_LOG_ERR(NETWORK, "Lost the server");
		hasLostServer = true;
	}
}

void Client::Handle(const net::Welcome& in_message)
{
	if (hasJoined)
	{
		Leave("It welcomed us twice");
		return;
	}

	if (AddBlockKinds(in_message.blocks) == false)
	{
		Leave("It has a block that makes no sense");
		return;
	}

	// Taken before the files are read, so that one saved meanwhile is read again.
	(void)GetBlockFilesTime(blockTypes, blockFiles.loadedTime);
	blockFiles.lastSeenTime = blockFiles.loadedTime;

	// There is no terrain yet to forget.
	bool wasTerrainForgotten = false;

	if (blockLooks.LoadAll(blockTypes, renderer, wasTerrainForgotten) != Error::NONE)
	{
		Leave("Some of its blocks could not be loaded");
		return;
	}

	SOLAR_LOG_TRACE(NETWORK, "Joined at tick {}, with {} kinds of block", in_message.tick, in_message.blocks.size());
	hasJoined = true;
	connection.Send(net::Ready{});
}

bool Client::AddBlockKinds(const std::vector<net::BlockKind>& in_blocks)
{
	return std::all_of(in_blocks.begin(), in_blocks.end(), [this](const net::BlockKind& in_block)
	{
		return blockTypes.Add({ .name = in_block.name, .isSolid = in_block.isSolid });
	});
}

void Client::Handle(const net::NewBlocks& in_message)
{
	const int first = blockTypes.GetCount();

	if (hasJoined == false || AddBlockKinds(in_message.blocks) == false)
	{
		Leave("It sent new blocks that make no sense");
		return;
	}

	// The reason has been logged, and the game can go on without seeing them.
	(void)blockLooks.Add(blockTypes, first, renderer);
}

void Client::Handle(const net::Goodbye& in_message)
{
	SOLAR_LOG_ERR(NETWORK, "The server said goodbye: {}", in_message.reason);
}

void Client::Handle(const net::TerrainArea& in_message)
{
	if (hasJoined == false || world::TerrainView::HasRoomFor(in_message.box) == false)
	{
		Leave("It sent terrain there is no room for");
		return;
	}

	world::ForEachIn(terrainView.GetBox(), [&](const world::ChunkCoord& in_chunk)
	{
		if (in_message.box.Contains(in_chunk) == false)
		{
			world.terrain.RemoveChunk(in_chunk);
		}
	});

	terrainView.SetBox(in_message.box, renderer);
	terrainView.SetStillToCome(in_message.stillToCome);
}

void Client::Handle(const net::ChunkBlocks& in_message)
{
	std::array<world::BlockEntry, world::chunkBlockCount> blocks;

	if (terrainView.GetBox().Contains(in_message.coord) == false || world::UnpackChunk(in_message.packed, blockTypes, blocks) == false)
	{
		Leave("It sent a chunk that makes no sense");
		return;
	}

	world.terrain.SetChunk(in_message.coord, blocks);
	terrainView.Add(in_message.coord);
	terrainView.SetStillToCome(in_message.stillToCome);
}

void Client::Leave(std::string_view in_reason)
{
	SOLAR_LOG_ERR(NETWORK, "Left the server: {}", in_reason);
	connection.Close();
	hasLostServer = true;
}

void Client::Handle(const net::Entities& in_message)
{
	if (hasJoined == false)
	{
		Leave("It sent entities before welcoming us");
		return;
	}

	// An older message can arrive after a newer one, and news of a new block after both, as it goes by another lane.
	if (in_message.tick > heldTick && blockTypes.Has(in_message.held))
	{
		heldTick = in_message.tick;
		held = in_message.held;
	}

	entityView.Receive(in_message);
}

void Client::MoveEntities()
{
	entityView.Step(world.entities);

	if (entityView.GetNewestTick() > acknowledgedTick)
	{
		acknowledgedTick = entityView.GetNewestTick();
		connection.Send(net::GotEntities{ .tick = acknowledgedTick });
	}
}

void Client::Handle(const net::Pong& in_message)
{
	// One that took so long that another has been sent since is no use
	if (in_message.number == pingNumber)
	{
		roundTripMilliseconds = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - pingSent).count();
	}
}

void Client::Handle(const net::CommandReply& in_message)
{
	console.AddReply(in_message.kind, in_message.text);
}

void Client::Handle(const net::CommandList& in_message)
{
	serverCommands = in_message.commands;
	console.SetCommands(ListCommands());
}

void Client::AddCommands()
{
	const world::CallScope scope({ .world = &world, .commands = &commands, .package = "client" });

	commands::Add("help", [this](std::optional<std::string> in_command)
	{
		commands::ReplyWithHelp(ListCommands(), in_command);
	}, { .help = "Shows every command, or one", .parameters = "command", .access = commands::Access::EVERYONE });

	commands::Add("clear", [this]
	{
		console.Clear();
	}, { .help = "Empties the console", .access = commands::Access::EVERYONE });

	commands::Add("fullscreen", [this](std::optional<bool> in_isOn)
	{
		window.SetFullscreen(in_isOn.value_or(window.IsFullscreen() == false));
	}, { .help = "Fills the screen or goes back to a window, as F11 does", .access = commands::Access::EVERYONE });

	commands::Add("quit", [this]
	{
		wasToldToQuit = true;
	}, { .help = "Closes the game", .access = commands::Access::EVERYONE });

	console.SetCommands(ListCommands());
}

std::vector<commands::CommandInfo> Client::ListCommands() const
{
	std::vector<commands::CommandInfo> list = commands.List({ .caller = { .access = commands::Access::OWNER } });
	list.insert(list.end(), serverCommands.begin(), serverCommands.end());
	return list;
}

void Client::RunTyped()
{
	for (const std::string& text : console.TakeTyped())
	{
		RunTyped(text);
	}
}

void Client::RunTyped(const std::string& in_text)
{
	std::string_view line = in_text;
	const std::string_view name = commands::TakeName(line);

	std::string own;
	std::string theirs;

	for (const commands::CommandInfo& command : commands.List({ .caller = { .access = commands::Access::OWNER } }))
	{
		own = commands::IsNamed(command.name, name) ? command.name : own;
	}

	for (const commands::CommandInfo& command : serverCommands)
	{
		theirs = commands::IsNamed(command.name, name) ? command.name : theirs;
	}

	if (own.empty() == false && theirs.empty() == false)
	{
		console.AddReply(commands::ReplyKind::REFUSAL, text::Format("Which do you mean, {} or {}?", own, theirs));
		return;
	}

	// The server says so itself if it does not know it either
	if (own.empty() && hasJoined && commands::IsPlainLine(in_text))
	{
		connection.Send(net::RunCommand{ .text = in_text });
		return;
	}

	commands.Run(in_text, { .caller = { .access = commands::Access::OWNER } }, { .world = &world }, [this](commands::ReplyKind in_kind, std::string_view in_reply)
	{
		console.AddReply(in_kind, in_reply);
	});
}

void Client::SendPing()
{
	const auto now = std::chrono::steady_clock::now();

	if (now - pingSent < pingInterval)
	{
		return;
	}

	pingSent = now;
	connection.Send(net::Ping{ .number = ++pingNumber });
}

DVec3 Client::GetTerrainFocus() const
{
	if (followPlayer && GetPlayer().IsValid())
	{
		return world.entities.GetTransform(GetPlayer()).position;
	}

	// Flying, it is what the middle of the view rests on, since the camera itself may be far back
	// or high above. Where that is nothing, a point ahead, which brings the terrain there in
	const CameraBasis basis = GetCameraBasis(camera);
	const DVec3 origin = { camera.position.x, camera.position.y, camera.position.z };
	const DVec3 forward = { basis.forward.x, basis.forward.y, basis.forward.z };

	world::BlockHit hit;

	if (world::RaycastBlocks(world.terrain, origin, forward, flyFocusReach, hit))
	{
		return hit.point;
	}

	return origin + forward * flyFocusAhead;
}

void Client::UpdateTerrain()
{
	if (regenerateRequested)
	{
		regenerateRequested = false;
		connection.Send(net::RemakeTerrain{});
	}

	const DVec3 focus = GetTerrainFocus();

	if (hasJoined)
	{
		// The server knows where the player is, and need not hear of every step the camera takes either
		const bool isElsewhere = followPlayer == false;

		if (isElsewhere != toldFocus.has_value() || (isElsewhere && Distance(focus, *toldFocus) > watchStep))
		{
			toldFocus = isElsewhere ? std::optional(focus) : std::nullopt;
			connection.Send(net::Watch{ .isElsewhere = isElsewhere, .position = focus });
		}
	}

	terrainView.SetFocus(focus);
	terrainView.Update(world.terrain, renderer);

	const world::TerrainView::Status status = terrainView.GetStatus();

	// A little short of where the box is sure to reach, so the last of the fade is never cut off
	renderer.SetTerrainFade(
		Vec3(static_cast<float>(status.focus.x), static_cast<float>(status.focus.y), static_cast<float>(status.focus.z)),
		static_cast<float>(status.loadedRadius) - 2.0f
	);
}

Error Client::LoadScene()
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

	const Error uploadError = renderer.SetVoxelModels(models, SCENE_MODEL_COUNT);

	if (uploadError != Error::NONE)
	{
		return uploadError;
	}

	for (size_t index = 0; index < SCENE_MODEL_COUNT; ++index)
	{
		modelExtentsMeters[index] = Vec3(grids[index].size) * sources[index].voxelSize;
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

void Client::StartBenchmark(bool in_quitAfter)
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

Error Client::StartScript(std::string_view in_path)
{
	const Error error = script.Start(in_path);

	if (error == Error::NONE)
	{
		settings = DebugSettings{};

		// Only the script turns the camera, unless it asks for this
		settings.follow.swingsBehind = false;
		isPanelVisible = false;
		input::SetIgnored(true);
	}

	return error;
}

void Client::UpdateScript()
{
	const world::Entity controlled = GetPlayer();

	if (script.IsRunning() == false || world.entities.IsAlive(controlled) == false)
	{
		return;
	}

	const DevScript::Frame frame = script.Update(
		{
			.position = world.entities.GetTransform(controlled).position,
			.isOnGround = world.entities.GetCharacterState(controlled).onGround,
			.isTerrainLoaded = terrainView.GetStatus().IsComplete(),
		},
		settings
	);

	if (frame.teleport)
	{
		connection.Send(net::Teleport{ .position = *frame.teleport });
	}

	if (frame.snapsCamera)
	{
		steering.SetView(settings.follow.yawDegrees);
		followCamera.Reset(settings.follow);
		shownYaw = settings.follow.yawDegrees;
	}

	for (const player::ActionKind kind : frame.actions)
	{
		SendAction(kind, cursorOnBlock ? &cursorHit : nullptr);
	}

	for (const std::string& text : frame.typed)
	{
		console.Type(text);
	}

	if (frame.picture.empty() == false)
	{
		renderer.SaveNextFrame(frame.picture);
	}
}

void Client::SaveSettings()
{
	// They are the benchmark's or the script's own until it finishes
	if (benchmark.IsRunning() || script.IsRunning() || script.IsFinished())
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

void Client::UpdateSettings(float in_deltaTime)
{
	if (resetRequested)
	{
		resetRequested = false;
		settings = DebugSettings{};
		SOLAR_LOG_TRACE(CORE, "Every debug setting is back to its default");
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

void Client::Tick()
{
	const world::Entity controlled = GetPlayer();
	const bool isListening = script.IsRunning() == false && followPlayer && benchmark.IsRunning() == false && input::IsUiCapturingKeyboard() == false;

	player::Controls::Walk walk = controls.SampleWalk(isListening);
	player::Input sampled;

	if (script.IsRunning())
	{
		sampled = script.GetInput(world.entities.GetTransform(controlled).position);
		walk = { .keys = script.GetWalkKeys(), .isJumping = sampled.jump, .isSprinting = sampled.sprint };
	}

	// Really stopped, as going from one key to another often leaves a moment with neither pressed
	const DVec3 velocity = world.entities.GetCharacterState(controlled).velocity;
	const bool isStopped = steering.IsMoving() == false && std::hypot(velocity.x, velocity.z) < 0.1;

	if (isStopped && player::ChooseWay(walk.keys, { 0, 0 }) != IVec2(0, 0))
	{
		followCamera.SetOff(steering, settings.follow);
	}

	steering.Tick(walk.keys, world.entities.GetCharacterState(controlled), settings.follow);

	if (steering.HasChanged())
	{
		followCamera.EndLook(steering);
	}

	// A script walking to somewhere has a way of its own
	if (script.IsWalking() == false)
	{
		sampled.forward = steering.IsMoving() ? 1.0f : 0.0f;
		sampled.right = 0.0f;
		sampled.forwardYaw = glm::radians(steering.GetHeading());
		sampled.jump = walk.isJumping;
		sampled.sprint = walk.isSprinting;
	}

	sampled.cursorOnBlock = cursorOnBlock;
	sampled.cursorEntity = entityView.FindServerEntity(cursorEntity);

	if (cursorOnBlock)
	{
		sampled.cursorPoint = cursorHit.point;
		sampled.cursorNormal = { static_cast<double>(cursorHit.normal[0]), static_cast<double>(cursorHit.normal[1]), static_cast<double>(cursorHit.normal[2]) };
	}

	if (hasJoined)
	{
		connection.Send(net::PlayerInput{ .input = sampled });
		SendPing();
	}
}

void Client::UpdateDebugKeys()
{
	// Typing "1" into a panel field used to toggle smooth normals as well. The presses are
	// still consumed while a panel has the keyboard, so none is saved up to fire once it lets go.
	// A running benchmark owns the camera and the shading, so the keys are ignored then too
	const bool keyboardFree = input::IsUiCapturingKeyboard() == false && benchmark.IsRunning() == false;

	if (input::ConsumePresses(input::Key::NUM_1) > 0 && keyboardFree)
	{
		settings.shading.smoothNormals = !settings.shading.smoothNormals;
		SOLAR_LOG_TRACE(RENDER, "Smooth normals {}", settings.shading.smoothNormals ? "on" : "off");
	}

	if (input::ConsumePresses(input::Key::NUM_2) > 0 && keyboardFree)
	{
		settings.shading.shadows = !settings.shading.shadows;
		SOLAR_LOG_TRACE(RENDER, "Shadow rays {}", settings.shading.shadows ? "on" : "off");
	}

	if (input::ConsumePresses(input::Key::NUM_3) > 0 && keyboardFree)
	{
		settings.shading.ambientOcclusion = !settings.shading.ambientOcclusion;
		SOLAR_LOG_TRACE(RENDER, "Ambient occlusion {}", settings.shading.ambientOcclusion ? "on" : "off");
	}

	if (input::ConsumePresses(input::Key::NUM_4) > 0 && keyboardFree)
	{
		using Heatmap = ShadingSettings::Heatmap;

		const int next = (static_cast<int>(settings.shading.heatmap) + 1) % static_cast<int>(Heatmap::COUNT_);
		settings.shading.heatmap = static_cast<Heatmap>(next);

		// clang-format off
			SOLAR_LOG_TRACE(RENDER, "Heatmap {}",
				settings.shading.heatmap == Heatmap::STEPS ? "of traversal steps"
				: settings.shading.heatmap == Heatmap::VOXEL_READS ? "of voxel reads"
				: "off");
		// clang-format on
	}

	// Not for typing with, so it works whatever has the keyboard
	if (input::ConsumePresses(input::Key::F11) % 2 == 1)
	{
		window.SetFullscreen(window.IsFullscreen() == false);
	}

	if (input::ConsumePresses(input::Key::GRAVE) % 2 == 1)
	{
		console.isOpen = console.isOpen == false;
	}

	if (input::ConsumePresses(input::Key::F1) > 0 && keyboardFree)
	{
		isPanelVisible = !isPanelVisible;
	}

	if (input::ConsumePresses(input::Key::F) > 0 && keyboardFree)
	{
		followPlayer = !followPlayer;
		SOLAR_LOG_TRACE(CORE, "{}", followPlayer ? "Following the player" : "Flying freely");
	}
}

void Client::Draw(float in_deltaTime, float in_alpha)
{
	if (startBenchmarkRequested)
	{
		startBenchmarkRequested = false;
		StartBenchmark(false);
	}

	UpdateDebugKeys();
	UpdateScript();

	// Consumed every frame whoever uses it, so motion from before a drag or a look does not arrive as
	// a jump when one starts. It is reported with the cursor visible as well
	const Vec2 mouseDelta = input::ConsumeMouseDelta();
	const bool isLookingNow = UpdateLook();

	if (benchmark.IsRunning())
	{
		// Or whatever was pressed meanwhile would all turn the camera once it is over
		controls.IgnoreCamera();

		benchmark.Update(in_deltaTime, settings.shading);

		if (benchmark.IsRunning() == false)
		{
			settings = settingsBeforeBenchmark;
			camera = cameraBeforeBenchmark;
			followPlayer = followedBeforeBenchmark;
		}
	}
	else if (followPlayer && GetPlayer().IsValid())
	{
		UpdateFollowCamera(mouseDelta, in_deltaTime, in_alpha);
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

	UpdateCutaway(in_deltaTime, in_alpha);
	UpdateCursor();
	UpdateSelection();
	UpdateHotReload(in_deltaTime);
	BuildInstances(in_alpha);
	UpdateReadouts();
	RunTyped();
	console.Update();

	renderer.SetShadingSettings(settings.shading);
	renderer.SetLightSettings(settings.lights);

	// The air starts at the player rather than at the camera, which goes further back the narrower its field of view
	AtmosphereSettings atmosphere = settings.atmosphere;
	atmosphere.fogStart = followPlayer && benchmark.IsRunning() == false ? OrbitDistanceForExtent(settings.follow.extent, camera.fovY) : 0.0f;
	renderer.SetAtmosphereSettings(atmosphere);
	renderer.SetPostSettings(settings.post);
	renderer.SetCutaway(cutaway.GetView());
	renderer.SetHeldBlock(followPlayer && benchmark.IsRunning() == false ? held : world::BlockEntry{});

	renderer.Render(camera, instances.data(), static_cast<int>(instances.size()), debugUi);
}

void Client::BuildInstances(float in_alpha)
{
	instances.assign(sceneInstances, sceneInstances + sceneInstanceCount);

	const auto hide = [&](VoxelInstance& inout_instance, const DVec3& in_position)
	{
		inout_instance.isShown = cutaway.IsDrawn(in_position, true);
		inout_instance.wasShown = cutaway.IsDrawn(in_position, false);
		inout_instance.isInRoom = cutaway.IsWithPlayer(in_position);
		inout_instance.fade = cutaway.GetFade(in_position);
	};

	for (VoxelInstance& instance : instances)
	{
		hide(instance, { instance.position.x, instance.position.y, instance.position.z });
	}

	const world::Entity controlled = GetPlayer();

	world.entities.ForEachDrawn(in_alpha, [&](world::Entity in_entity, const world::Transform& in_transform, world::ModelId in_model)
	{
		const std::string_view name = world.entities.GetModelName(in_model);
		const NamedModel* const named = FindNamedModel(name);

		if (named == nullptr)
		{
			if (std::find(unknownModels.begin(), unknownModels.end(), in_model) == unknownModels.end())
			{
				SOLAR_LOG_WARN(RENDER, "Nothing has loaded a model called {}, so entities using it are not drawn", name);
				unknownModels.push_back(in_model);
			}

			return;
		}

		const bool isPlayer = followPlayer && in_entity == controlled;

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
			.isInRoom = isPlayer,
			.showsThrough = isPlayer,
		});

		if (isPlayer == false)
		{
			hide(instances.back(), in_transform.position);
		}
	});
}

bool Client::UpdateLook()
{
	// The fly camera looks while the right button is held, the follow camera while Alt is, with no
	// button needed. A look already underway continues regardless of what the UI thinks, because
	// relative mouse mode hides the cursor and ImGui's idea of where it is stops being meaningful. Only
	// starting one yields, which is what stops a right-drag on a panel or Alt typed into a field
	// grabbing the view
	const bool following = followPlayer && GetPlayer().IsValid();
	const bool flyLook = following == false && input::IsMouseButtonDown(input::MouseButton::RIGHT) && (isLooking || input::IsUiCapturingMouse() == false);
	const bool followLook = following && input::IsKeyDown(input::Key::LEFT_ALT) && (isLooking || input::IsUiCapturingKeyboard() == false);
	const bool wantsLook = flyLook || followLook;

	if (wantsLook != isLooking)
	{
		isLooking = wantsLook;
		window.SetRelativeMouseMode(isLooking);
	}

	return isLooking;
}

void Client::UpdateFollowCamera(const Vec2& in_mouseDelta, float in_deltaTime, float in_alpha)
{
	const world::Entity controlled = GetPlayer();
	world::Transform followed;

	if (world.entities.GetDrawnTransform(controlled, in_alpha, followed) == false)
	{
		return;
	}

	// The panel, a script or a reset has turned it since the last frame
	if (settings.follow.yawDegrees != shownYaw)
	{
		steering.GlideTo(settings.follow.yawDegrees);
	}

	player::CameraInput asked = controls.SampleCamera(window, in_mouseDelta, isLooking, in_deltaTime);

	if (script.IsRunning())
	{
		const Vec2 drag = script.GetDrag() * glm::degrees(lookSensitivity);

		asked.isDragging = drag != Vec2(0.0f, 0.0f);
		asked.drag = { drag.x, -drag.y };
		asked.turn = -script.GetArrows();
	}

	followCamera.Update(asked, { .position = followed.position, .character = world.entities.GetCharacterState(controlled) }, steering, settings.follow, in_deltaTime, in_alpha);
	camera = followCamera.GetCamera();

	settings.follow.yawDegrees = std::remainder(steering.GetRest(), 360.0f);
	shownYaw = settings.follow.yawDegrees;
}

void Client::UpdateFlyCamera(const Vec2& in_look, float in_deltaTime)
{
	controls.IgnoreCamera();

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
		if (input::IsKeyDown(input::Key::W))
		{
			move += basis.forward;
		}
		if (input::IsKeyDown(input::Key::S))
		{
			move -= basis.forward;
		}
		if (input::IsKeyDown(input::Key::D))
		{
			move += basis.right;
		}
		if (input::IsKeyDown(input::Key::A))
		{
			move -= basis.right;
		}
		if (input::IsKeyDown(input::Key::E))
		{
			move += basis.up;
		}
		if (input::IsKeyDown(input::Key::Q))
		{
			move -= basis.up;
		}
	}

	// Normalising keeps diagonals the same speed as straight lines, and the zero check stops
	// us normalising a zero vector
	if (move != Vec3(0.0f))
	{
		camera.position += normalize(move) * speed * in_deltaTime;
	}
}

void Client::UpdateCutaway(float in_deltaTime, float in_alpha)
{
	const world::Entity controlled = GetPlayer();
	world::Transform followed;

	// Flying and the benchmark show the world as it is
	if (settings.follow.seeThrough == false || followPlayer == false || benchmark.IsRunning() || world.entities.GetDrawnTransform(controlled, in_alpha, followed) == false)
	{
		cutaway.Reset();
		return;
	}

	Camera sight = followCamera.GetSettled();
	sight.pitch = std::min(sight.pitch, glm::radians(shallowestSight));
	const Vec3 facing = GetCameraBasis(sight).forward;

	const Cutaway::Look from = {
		.camera = { followCamera.GetSettled().position.x, followCamera.GetSettled().position.y, followCamera.GetSettled().position.z },
		.forward = { facing.x, facing.y, facing.z },
		.passes = followCamera.GetPasses(),
	};

	const Cutaway::Settings look = {
		.edgeHeight = settings.follow.wallEdge,
		.seeAhead = settings.follow.seeAhead,
		.outline = settings.follow.roomOutline,
	};

	cutaway.Update(world.terrain, followed.position, world.entities.GetCharacterState(controlled).onGround, from, look, in_deltaTime);

	if (script.IsRunning())
	{
		script.Describe(text::Format("{} heading {:.1f} resting {:.1f} at {:.2f} {:.2f} {:.2f} looking {:.1f} {:.1f}", cutaway.Describe(), steering.GetHeading(), steering.GetRest(), followed.position.x, followed.position.y, followed.position.z, glm::degrees(camera.yaw), glm::degrees(camera.pitch)));
	}
}

void Client::UpdateCursor()
{
	// Nothing under a panel, or under a cursor that is hidden for looking
	bool isPointing = isLooking == false && input::IsUiCapturingMouse() == false;
	Vec2 position = input::GetCursorPosition();

	if (script.IsRunning())
	{
		int width = 0;
		int height = 0;
		window.GetSize(width, height);

		isPointing = script.GetPointer().has_value();
		position = script.GetPointer().value_or(Vec2(0.0f)) * Vec2(width, height);
	}

	cursorOnBlock = isPointing && FindBlockAt(position, cursorHit);

	const double reachMeters = cursorOnBlock ? cursorHit.distance : cursorReach;
	cursorEntity = isPointing ? FindEntityAt(position, reachMeters) : world::Entity{};
}

void Client::SendAction(player::ActionKind in_kind, const world::BlockHit* in_hit)
{
	if (hasJoined == false)
	{
		return;
	}

	player::Action action = { .kind = in_kind };

	if (in_hit != nullptr)
	{
		const int64_t* const block = in_hit->block;
		const int* const normal = in_hit->normal;

		// A ray that starts inside a block enters it through no face.
		action.isOnBlock = normal[0] != 0 || normal[1] != 0 || normal[2] != 0;
		action.block = { block[0], block[1], block[2] };
		action.beside = { block[0] + normal[0], block[1] + normal[1], block[2] + normal[2] };
	}

	connection.Send(net::PlayerAction{ .action = action });
}

void Client::ReadActions()
{
	// Consumed whoever they are for, so a click on a panel is not saved up
	const std::vector<input::Click> clicks = input::ConsumeClicks();
	const bool isPicking = input::ConsumePresses(input::Key::C) > 0 && input::IsUiCapturingKeyboard() == false;

	// Flying uses the right button to look, and a hidden cursor is not over anything
	if (followPlayer == false || isLooking || benchmark.IsRunning() || input::IsUiCapturingMouse())
	{
		return;
	}

	for (const input::Click& click : clicks)
	{
		// Turns the camera
		if (click.button == input::MouseButton::MIDDLE)
		{
			continue;
		}

		++(click.button == input::MouseButton::LEFT ? debugUi.leftClicks : debugUi.rightClicks);

		world::BlockHit hit;
		const bool isOnBlock = FindBlockAt(click.position, hit);
		const bool isPrimary = click.button == input::MouseButton::LEFT;
		SendAction(isPrimary ? player::ActionKind::PRIMARY : player::ActionKind::SECONDARY, isOnBlock ? &hit : nullptr);

		clickedBlockName.clear();

		if (isOnBlock)
		{
			const world::BlockEntry entry = world.terrain.GetBlock(hit.block[0], hit.block[1], hit.block[2]);
			clickedBlockName = blockTypes.Get(world::BlockTypeOf(entry)).name;
		}

		debugUi.clickedBlockName = clickedBlockName.c_str();
	}

	if (isPicking)
	{
		world::BlockHit hit;
		SendAction(player::ActionKind::PICK, FindBlockAt(input::GetCursorPosition(), hit) ? &hit : nullptr);
	}
}

std::optional<DVec3> Client::TryGetDirectionAt(Vec2 in_position) const
{
	int width = 0;
	int height = 0;
	window.GetSize(width, height);

	if (width <= 0 || height <= 0)
	{
		return std::nullopt;
	}

	// The ray through it, built as the renderer builds a pixel's: across the view by the
	// field of view, scaled by the window's shape. The scene fills the whole window, so the window's
	// own size is the right one to measure it against
	const float aspect = static_cast<float>(width) / static_cast<float>(height);
	const float tanHalf = glm::tan(camera.fovY * 0.5f);
	const float ndcX = 2.0f * in_position.x / static_cast<float>(width) - 1.0f;
	const float ndcY = 1.0f - 2.0f * in_position.y / static_cast<float>(height);

	const CameraBasis basis = GetCameraBasis(camera);
	const Vec3 direction = basis.forward + basis.right * (ndcX * tanHalf * aspect) + basis.up * (ndcY * tanHalf);

	const Vec3 normalized = glm::normalize(direction);
	return DVec3{ normalized.x, normalized.y, normalized.z };
}

bool Client::FindBlockAt(const Vec2& in_position, world::BlockHit& out_hit) const
{
	const std::optional<DVec3> direction = TryGetDirectionAt(in_position);
	const DVec3 origin = { camera.position.x, camera.position.y, camera.position.z };

	return direction.has_value() && cutaway.Raycast(world.terrain, origin, *direction, cursorReach, out_hit);
}

world::Entity Client::FindEntityAt(Vec2 in_position, double in_reachMeters) const
{
	const std::optional<DVec3> direction = TryGetDirectionAt(in_position);
	const DVec3 origin = { camera.position.x, camera.position.y, camera.position.z };
	world::Entity nearest;
	double nearestMeters = in_reachMeters;

	if (direction.has_value() == false)
	{
		return nearest;
	}

	const auto testEntity = [&](
								world::Entity in_entity,
								const world::Transform& in_transform,
								world::ModelId in_model
							)
	{
		const NamedModel* const named = FindNamedModel(world.entities.GetModelName(in_model));

		if (named == nullptr || named->isSelectable == false || in_entity == GetPlayer())
		{
			return;
		}

		if (cutaway.IsDrawn(in_transform.position, true) == false)
		{
			return;
		}

		const Vec3 extent = modelExtentsMeters[static_cast<size_t>(named->model)] * in_transform.scale;
		const std::optional<double> meters =
			TryIntersectModel(origin, *direction, in_transform, extent, nearestMeters);

		if (meters.has_value())
		{
			nearest = in_entity;
			nearestMeters = *meters;
		}
	};

	world.entities.ForEachDrawn(1.0f, testEntity);
	return nearest;
}

void Client::UpdateTraffic()
{
	const auto now = std::chrono::steady_clock::now();
	const std::chrono::duration<float> elapsed = now - trafficMeasured;

	if (elapsed < std::chrono::seconds(1))
	{
		return;
	}

	std::vector<net::Traffic> traffic(connection.GetSent().begin(), connection.GetSent().end());
	traffic.insert(traffic.end(), connection.GetReceived().begin(), connection.GetReceived().end());
	trafficBefore.resize(traffic.size());
	messageReadouts.clear();

	for (size_t index = 0; index < traffic.size(); ++index)
	{
		messageReadouts.push_back({
			.name = traffic[index].name.data(),
			.isSent = index < connection.GetSent().size(),
			.perSecond = static_cast<float>(traffic[index].count - trafficBefore[index].count) / elapsed.count(),
			.bytesPerSecond = static_cast<float>(traffic[index].bytes - trafficBefore[index].bytes) / elapsed.count(),
			.total = traffic[index].count,
		});
	}

	trafficBefore = std::move(traffic);
	trafficMeasured = now;
}

void Client::UpdateReadouts()
{
	UpdateTraffic();
	debugUi.messages = messageReadouts.data();
	debugUi.messageCount = static_cast<int>(messageReadouts.size());
	debugUi.roundTripMilliseconds = roundTripMilliseconds;
	debugUi.smoothingMilliseconds = static_cast<float>(entityView.GetTicksBehind() * world::tickSeconds * 1000.0);

	debugUi.isBenchmarking = benchmark.IsRunning();
	debugUi.instanceCount = static_cast<int>(instances.size());

	const world::Entity controlled = GetPlayer();
	debugUi.hasPlayer = world.entities.IsAlive(controlled);

	if (debugUi.hasPlayer)
	{
		const world::CharacterState state = world.entities.GetCharacterState(controlled);

		debugUi.playerPosition = world.entities.GetTransform(controlled).position;
		debugUi.playerVelocity = state.velocity;
		debugUi.playerOnGround = state.onGround;
	}

	debugUi.cursorOnBlock = cursorOnBlock;

	if (cursorOnBlock)
	{
		const world::BlockEntry entry = world.terrain.GetBlock(cursorHit.block[0], cursorHit.block[1], cursorHit.block[2]);
		cursorBlockName = blockTypes.Get(world::BlockTypeOf(entry)).name;

		std::copy(std::begin(cursorHit.block), std::end(cursorHit.block), std::begin(debugUi.cursorBlock));
		debugUi.cursorBlockName = cursorBlockName.c_str();
		debugUi.cursorDistance = cursorHit.distance;
	}

	debugUi.seed = server->GetWorld().seed;
	debugUi.chunkCount = 0;
	world.terrain.ForEachChunk([this](const world::ChunkCoord&, const world::Chunk&)
	{
		++debugUi.chunkCount;
	});

	const world::TerrainView::Status terrain = terrainView.GetStatus();
	debugUi.terrainMin[0] = static_cast<int>(terrain.box.min.x);
	debugUi.terrainMin[1] = static_cast<int>(terrain.box.min.y);
	debugUi.terrainMin[2] = static_cast<int>(terrain.box.min.z);
	debugUi.terrainSize[0] = static_cast<int>(terrain.box.size.x);
	debugUi.terrainSize[1] = static_cast<int>(terrain.box.size.y);
	debugUi.terrainSize[2] = static_cast<int>(terrain.box.size.z);
	debugUi.pendingChunks = terrain.pending;
	debugUi.lastFillMilliseconds = terrain.lastFillMilliseconds;
	debugUi.entityCount = world.entities.GetAliveCount();

	const ModuleRuntime& modules = server->GetModules();
	moduleReadouts.resize(static_cast<size_t>(modules.GetModuleCount()));

	for (int index = 0; index < modules.GetModuleCount(); ++index)
	{
		const ModuleRuntime::ModuleStatus status = modules.GetModuleStatus(index);

		// The runtime keeps the name for as long as it exists, and it is loaded with a C string
		moduleReadouts[static_cast<size_t>(index)] = {
			.name = status.name.data(),
			.isRunning = status.isRunning,
			.buildCount = status.buildCount,
			.tickMilliseconds = status.tickMilliseconds,
			.memory = status.memory,
		};
	}

	debugUi.modules = moduleReadouts.data();
	debugUi.moduleCount = static_cast<int>(moduleReadouts.size());
}

void Client::UpdateHotReload(float in_deltaTime)
{
	sinceLastPoll += in_deltaTime;

	if (sinceLastPoll < hotReloadInterval)
	{
		return;
	}

	sinceLastPoll = 0.0f;

	ReloadChangedModels();
	ReloadChangedBlocks();
}

void Client::ReloadChangedModels()
{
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
	(void)LoadScene();
}

void Client::ReloadChangedBlocks()
{
	int64_t time = 0;

	if (hasJoined == false || GetBlockFilesTime(blockTypes, time) != Error::NONE)
	{
		return;
	}

	// Only once they have stopped changing, as with models.
	const bool hasSettled = time != blockFiles.loadedTime && time == blockFiles.lastSeenTime;

	blockFiles.lastSeenTime = time;

	if (hasSettled == false)
	{
		return;
	}

	// Even if they cannot be read, so that a mistake is reported once.
	blockFiles.loadedTime = time;

	bool wasTerrainForgotten = false;
	const Error error = blockLooks.LoadAll(blockTypes, renderer, wasTerrainForgotten);

	if (wasTerrainForgotten)
	{
		terrainView.AddAll(world.terrain);
	}

	if (error != Error::NONE)
	{
		SOLAR_LOG_ERR(CORE, "The blocks were not updated");
		return;
	}

	SOLAR_LOG_INFO(CORE, "Updated the blocks from their files");
}

void Client::UpdateSelection()
{
	settings.modelIndex = glm::clamp(settings.modelIndex, 0, modelCount - 1);

	const bool modelChanged = settings.modelIndex != appliedModelIndex;
	const bool shownChanged = settings.showTestProps != appliedShowTestProps;

	if (modelChanged == false && shownChanged == false)
	{
		return;
	}

	if (LoadScene() == Error::NONE)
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
