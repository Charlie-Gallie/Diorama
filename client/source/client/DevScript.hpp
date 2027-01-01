#pragma once

#include "player/WalkKeys.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/core/Error.hpp"
#include "solar/core/Math.hpp"
#include "solar/player/Player.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace solar
{
struct DebugSettings;

// Plays the game from a text file, so something that was seen once can be seen again exactly, frame by frame.
// While one runs each frame is one tick, however long it took to draw, and the keyboard and saved settings are ignored.
//
// One command to a line, and # starts a comment:
//
//   teleport x y z            stands the player somewhere in metres, and waits for the terrain and for it to land
//   walk x z                  walks in a straight line until it is there, or gets no closer
//   sprint x z                the same, faster
//   hold right forward        keeps walking that way as WASD does, from -1 to 1 each. 0 0 stops
//   arrows right up           holds the arrow keys, from -1 to 1 each. 0 0 lets go
//   drag right down           turns with Alt held, in pixels of mouse a frame. 0 0 lets go
//   jump                      once
//   camera yaw pitch extent   puts the camera somewhere, in degrees and metres of height in view
//   turn yaw                  glides to a yaw as Q and E do, without waiting for it
//   orbit degrees seconds     turns steadily by so much, as the arrow keys do, and waits
//   set name value            any setting as the settings file writes it
//   point right down          holds the cursor at a place in the window, from 0 to 1 each.
//                             Until then there is no cursor.
//   click left                a click of the left or right button wherever the cursor points
//   pick                      picks the block there, as C does
//   command anything         as typed into the console
//   wait seconds
//   screenshot name           not while recording, which has the frame already
//   record name               saves every frame until the next stop, with a line about each in name.txt
//   stop
//   quit                      which running out of lines does too
//
// Pictures go in a captures folder beside the executable
class DevScript
{
public:
	[[nodiscard]] Error Start(std::string_view in_path);

	bool IsRunning() const
	{
		return isRunning;
	}
	bool IsFinished() const
	{
		return isFinished;
	}

	// What the commands need to know about the frame about to be drawn
	struct State
	{
		DVec3 position;
		bool isOnGround = false;
		bool isTerrainLoaded = false;
	};

	// What the frame about to be drawn should do
	struct Frame
	{
		// The camera should be where the settings say at once rather than gliding there
		bool snapsCamera = false;

		// Where to put the player first, if anywhere
		std::optional<DVec3> teleport;

		// Where to save it, or empty
		std::string picture;

		// What to do where the cursor points.
		std::vector<player::ActionKind> actions;

		// What to type into the console
		std::vector<std::string> typed;
	};

	// Called once a frame before the camera moves. Runs every command up to the next one that has to wait
	Frame Update(const State& in_state, DebugSettings& inout_settings);

	// Adds a line about the frame that was just built to the recording, if there is one, or to the log for a screenshot
	void Describe(std::string_view in_line);

	// Where the cursor is, across and down the window from 0 to 1, if the script has set it.
	const std::optional<Vec2>& GetPointer() const
	{
		return pointer;
	}

	// What the player is asked to do this tick
	player::Input GetInput(const DVec3& in_position);

	// The keys it holds down for that, unless it is on its way somewhere. Called once a tick
	player::WalkKeys GetWalkKeys();

	// Whether it is on its way somewhere, rather than going whichever way it is held
	bool IsWalking() const
	{
		return destination.has_value();
	}

	// What the arrow keys and the mouse are doing to the camera
	Vec2 GetArrows() const
	{
		return heldArrows;
	}
	Vec2 GetDrag() const
	{
		return heldDrag;
	}

private:
	struct Command
	{
		std::string name;
		std::vector<std::string> words;
		std::vector<double> numbers;

		// Everything after the name
		std::string text;
		int line = 0;
	};

	// Whether the command has done all it will, so the next can start. The first call for each is on the frame it starts
	bool Run(const Command& in_command, const State& in_state, DebugSettings& inout_settings, Frame& inout_frame);

	void StopRecording();

	std::vector<Command> commands;
	std::optional<Vec2> pointer;
	size_t next = 0;
	bool isRunning = false;
	bool isFinished = false;

	// Frames since the command being run started, and the closest a walk has come and when
	int frames = 0;
	double closest = 0.0;
	int closestFrame = 0;

	std::optional<DVec3> destination;
	bool isSprinting = false;
	bool isJumping = false;
	float heldRight = 0.0f;
	float heldForward = 0.0f;

	// Which of those keys were down a tick ago, to tell what was pressed since
	IVec2 keysBefore = { 0, 0 };
	Vec2 heldArrows = { 0.0f, 0.0f };
	Vec2 heldDrag = { 0.0f, 0.0f };
	double startYaw = 0.0;

	std::string screenshot;
	std::string recording;
	std::string descriptions;
	int recordedFrames = 0;
};
}
