#pragma once

#include "client/BlockLooks.hpp"
#include "client/Benchmark.hpp"
#include "client/DebugSettings.hpp"
#include "client/DevScript.hpp"
#include "commands/Registry.hpp"
#include "cutaway/Cutaway.hpp"
#include "net/Endpoint.hpp"
#include "player/Controls.hpp"
#include "player/FollowCamera.hpp"
#include "player/Steering.hpp"
#include "solar/client/Console.hpp"
#include "solar/client/DebugUiHook.hpp"
#include "solar/core/Error.hpp"
#include "solar/platform/Window.hpp"
#include "solar/player/Player.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/Renderer.hpp"
#include "solar/render/VoxelModel.hpp"
#include "solar/world/Block.hpp"
#include "world/BlockTypes.hpp"
#include "world/CharacterMotor.hpp"
#include "world/EntityView.hpp"
#include "world/TerrainView.hpp"
#include "world/WorldState.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace solar
{
class Server;

struct WindowOptions
{
	const char* title = "";
	int32_t width = 1280;
	int32_t height = 720;
	bool isMaximised = false;
};

// One player's game: the window, their input, the camera and everything drawn. It decides nothing about
// the world. It asks the server for what the player wants, and draws what the server says there is.
//
// It also still holds what stands in for things that do not exist yet: the test models, the models the
// entities use and the switches the devtools panel changes
class Client
{
public:
	// Opens the window and sets up drawing
	[[nodiscard]] Error Initialize(const WindowOptions& in_window, DebugUiCallback in_debugUi);

	// Loads what is needed whatever the world is and asks to join the server. All three have to outlive this. The
	// conditions are for the debug panel to change
	[[nodiscard]] Error Join(const Server& in_server, net::Connection& inout_connection, net::FakeConditions& inout_conditions);

	// Acts on whatever the server has said
	void ReadMessages();

	// Moves the entities on by one tick, to where the server has said they are. After ReadMessages, once a tick
	void MoveEntities();

	// Tells the server what the player asks for in the coming tick: the keys as they are now, any presses
	// since the last tick and the block under the cursor. Once a tick, so a tap between two frames is not
	// lost or doubled
	void Tick();

	// Waits for the graphics card to have room for another frame
	void WaitUntilReady()
	{
		renderer.WaitUntilReady();
	}

	// Tells the server what was clicked or picked.
	// Called straight after the events are read, while the camera is still where it was when the player clicked.
	void ReadActions();

	// Tells the server where the terrain is needed, if that is not around the player, and puts the chunks that have
	// arrived on the GPU
	void UpdateTerrain();

	// Moves the camera, applies anything the debug panel changed last frame and draws. The alpha is how far
	// between the last two ticks this frame lands, for drawing what moves in ticks
	void Draw(float in_deltaTime, float in_alpha);

	// Moves to the first camera preset and times a fixed list of shading setups from it, with the
	// camera and the debug keys ignored until it is done. in_quitAfter ends the run once it has
	// logged its results, for --benchmark
	void StartBenchmark(bool in_quitAfter);

	// Plays the game from a file of commands and then asks to quit, for --script. The default settings are used and
	// nothing is saved, so it is the same each time
	[[nodiscard]] Error StartScript(std::string_view in_path);
	bool IsScripted() const
	{
		return script.IsRunning();
	}

	bool IsMinimised() const
	{
		return window.IsMinimised();
	}
	bool WantsToQuit() const
	{
		return wasClosed || wasToldToQuit || hasLostServer || (quitAfterBenchmark && benchmark.IsFinished()) || script.IsFinished();
	}

	// Writes the settings if they have changed. They are saved while running too, so this only catches
	// what was changed in the last moment before closing
	void SaveSettings();

private:
	void Handle(const net::Welcome& in_message);
	void Handle(const net::Goodbye& in_message);
	void Handle(const net::TerrainArea& in_message);
	void Handle(const net::ChunkBlocks& in_message);
	void Handle(const net::Entities& in_message);
	void Handle(const net::Pong& in_message);
	void Handle(const net::CommandReply& in_message);
	void Handle(const net::CommandList& in_message);
	void Handle(const net::NewBlocks& in_message);

	// Takes over the kinds of block the server has. Returns false if they make no sense.
	[[nodiscard]] bool AddBlockKinds(const std::vector<net::BlockKind>& in_blocks);

	// The server has said something it never should, so there is no telling what else is wrong
	void Leave(std::string_view in_reason);

	// Adds the few commands that are only about this window and never reach the server
	void AddCommands();

	// Has whatever was typed into the console done, here or by the server
	void RunTyped();
	void RunTyped(const std::string& in_text);

	// Its own and the server's
	std::vector<commands::CommandInfo> ListCommands() const;

	void SendPing();
	void UpdateTraffic();

	// The entity the player controls
	world::Entity GetPlayer() const
	{
		return entityView.GetPlayer();
	}

	// Where the terrain is needed: the player while following, or where the fly camera is looking
	DVec3 GetTerrainFocus() const;

	void UpdateDebugKeys();

	// Holding the right button while flying or Alt while following turns the camera, hiding the cursor. True while it does
	bool UpdateLook();

	void UpdateSettings(float in_deltaTime);
	void UpdateScript();

	void UpdateFlyCamera(const Vec2& in_look, float in_deltaTime);
	void UpdateFollowCamera(const Vec2& in_mouseDelta, float in_deltaTime, float in_alpha);

	void UpdateCutaway(float in_deltaTime, float in_alpha);
	void UpdateCursor();

	// The block drawn at a place in the window, in the units of input::GetCursorPosition
	// Sends something the player did, at a block or at nothing.
	void SendAction(player::ActionKind in_kind, const world::BlockHit* in_hit);
	bool FindBlockAt(const Vec2& in_position, world::BlockHit& out_hit) const;

	// Finds the entity drawn at a place in the window, at most in_reachMeters away.
	// Uses the box around its model, so a hole in the model counts as part of it.
	world::Entity FindEntityAt(Vec2 in_position, double in_reachMeters) const;

	// The unit vector from the camera towards a place in the window.
	// Returns nothing if the window has no area.
	std::optional<DVec3> TryGetDirectionAt(Vec2 in_position) const;

	void UpdateSelection();
	void UpdateHotReload(float in_deltaTime);
	void ReloadChangedModels();
	void ReloadChangedBlocks();
	void UpdateReadouts();
	void BuildInstances(float in_alpha);

	// Uploads every model the scene and the entities use, then places the test props. Called again
	// whenever the panel picks a different model, or what is shown changes
	[[nodiscard]] Error LoadScene();

	// The renderer draws into the window, so it is declared after and goes first
	Window window;
	Renderer renderer;

	// Closed while it was still minimised, before anything could be drawn
	bool wasClosed = false;

	// By a command
	bool wasToldToQuit = false;

	net::ClientEndpoint connection;

	// Whether the server has let us in, and whether it has gone since
	bool hasJoined = false;
	bool hasLostServer = false;

	// The ping being timed, or the last one, and how long that took
	uint32_t pingNumber = 0;
	std::chrono::steady_clock::time_point pingSent;
	float roundTripMilliseconds = 0.0f;

	// Every kind of message in both directions, over the last second, and what the totals were before it
	std::vector<DebugUiContext::Message> messageReadouts;
	std::vector<net::Traffic> trafficBefore;
	std::chrono::steady_clock::time_point trafficMeasured;

	// Set by Join when the server is in the same process, and only for the debug panel to show more about it
	const Server* server = nullptr;

	// What the server has told us there is. A block has the same number here as there
	world::BlockTypes blockTypes;
	world::WorldState world{ blockTypes };

	// Where the server was last told the terrain is needed, if not around the player
	std::optional<DVec3> toldFocus;

	world::TerrainView terrainView;
	world::EntityView entityView;

	// The block the server has said the player holds, and when it said so.
	world::BlockEntry held;
	uint64_t heldTick = 0;

	// The last news of the entities the server was told has arrived
	uint64_t acknowledgedTick = 0;

	Camera camera;

	// Walking and the camera that follows, from what is pressed to where it looks from
	player::Controls controls;
	player::Steering steering;
	player::FollowCamera followCamera;

	DebugSettings settings;
	DebugUiContext debugUi;
	Console console;

	// Its own commands, and the ones the server has said there are
	commands::Registry commands;
	std::vector<commands::CommandInfo> serverCommands;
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

	// The size of each model that LoadScene uploaded.
	std::array<Vec3, maxModels> modelExtentsMeters{};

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

	// The same for the files of every block and material.
	struct WatchedBlocks
	{
		int64_t loadedTime = 0;
		int64_t lastSeenTime = 0;
	};

	WatchedBlocks blockFiles;

	// What each kind of block is drawn with.
	BlockLooks blockLooks;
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
	world::Entity cursorEntity;
	std::string cursorBlockName;
	std::string clickedBlockName;

	std::vector<DebugUiContext::Module> moduleReadouts;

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
