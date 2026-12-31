#pragma once

#include "player/WalkKeys.hpp"
#include "solar/core/Math.hpp"
#include "solar/render/Camera.hpp"
#include "solar/world/World.hpp"

namespace solar::player
{
	// Turns the walk keys into the way the player goes, and works out which way the camera should face to follow. It runs once a
	// tick beside the player and knows nothing of windows, keyboards or the terrain, so it can be tried out on its own.
	//
	// W goes away from the camera and the other keys to that side of it, at once. How long A or D is held decides the rest, with
	// nothing special about a tap:
	//
	//   - Let go quickly and it was a step to one side. The camera has not moved, and W still goes the way it did
	//   - Held a little longer the camera comes round behind. It ends up where it had got to when the key was let go, or on
	//     one of eight ways if the settings say so
	//   - Held on they go round in a circle, a tight one with A or D alone and a wide one with W as well
	//
	// The camera only follows ground that is really covered. Running along a wall it looks along the wall, and against one it
	// faces it squarely, so whatever is walked up to is lined up with.
	//
	// The way walked is kept for as long as the same keys are held, so the camera coming round never bends it. Every angle is in
	// degrees about the vertical, measured as Camera does
	class Steering
	{
	public:
		void Tick(const WalkKeys& in_keys, const world::CharacterState& in_character, const FollowCameraSettings& in_settings);

		// The way to walk
		bool IsMoving() const { return way != IVec2(0, 0); }
		float GetHeading() const { return heading; }

		// Whether other keys were pressed or let go this tick, leaving some held
		bool HasChanged() const { return hasChanged; }

		// Where the camera faces, at a moment between the last two ticks, and where it would come to rest if every key was let go
		float GetView(float in_alpha) const { return viewBefore + (view - viewBefore) * in_alpha; }
		float GetRest() const;

		// How far the camera is likely to turn from here before long, so that what is in its way can go first
		float GetTurnAhead() const;

		// Faces the camera some way at once, or glides there the short way round
		void SetView(float in_degrees);
		void GlideTo(float in_degrees);

		// Turns the camera by steps, as Q and E do, or by any amount at once, as a mouse does. The way walked turns with it
		void TurnBySteps(int in_steps, float in_step);
		void TurnFreely(float in_degrees);

		// Makes the way somebody looks, this far off to one side, the way the camera rests, or the nearest of the eight ways to
		// it if snapped. The camera itself stays where it is until it glides there
		void TurnBehindLook(float in_degrees, bool in_isSnapped);

		// Carries on from a view this far off to one side, moving at some speed, rather than from its own
		void TakeOver(float in_degrees, float in_speed);

	private:
		void ChangeWay(const IVec2& in_before, bool in_isPressedAgain, float in_rest);
		void FeelWalls(const world::CharacterState& in_character);
		void Follow(const world::CharacterState& in_character, const FollowCameraSettings& in_settings);
		void TurnOn(const world::CharacterState& in_character, const FollowCameraSettings& in_settings);
		void TurnBy(float in_degrees);
		void KeepSmall();

		// Whether turning further to that side would only push harder against the wall
		bool IsWallOnSide(int in_side) const;

		IVec2 way = { 0, 0 };
		bool hasChanged = false;

		// From the settings
		bool restsOnEightWays = false;

		// The way walked
		float heading = 0.0f;

		// Where the camera faces now and a tick ago, how fast it is turning, and where it is on its way to
		float view = 0.0f;
		float viewBefore = 0.0f;
		float viewSpeed = 0.0f;
		float target = 0.0f;
		float glideRate = 12.0f;

		// A or D being held
		struct Turn
		{
			// 1 for right, -1 for left and 0 for neither
			int side = 0;

			// Where the camera rested when it was pressed, and how far round the key asked to go from there
			float from = 0.0f;
			float least = 0.0f;

			// Held for long enough that the camera follows, and the seconds since
			bool isMeant = false;
			float time = 0.0f;

			// How fast the way walked is going round, in degrees a second
			float rate = 0.0f;

			// How long W has been added to it, in seconds, and where the camera would have come to rest when it was
			float sinceForward = 1000.0f;
			float restBeforeForward = 0.0f;

			// Sliding along a wall or pushing against one, which the camera goes by instead
			bool isAtWall = false;
		};

		Turn turn;

		// How long that side has been pressed, in seconds. It drains away once let go rather than starting again, so tapping
		// away at a key adds up to holding it
		float push = 0.0f;
		int pushSide = 0;

		// How long S has been held, and whether the camera has come round behind somebody walking back. S goes away from it from
		// then on, until it is let go
		float backTime = 0.0f;
		bool isRound = false;

		// A wall that is in the way, or that nothing is
		struct Wall
		{
			bool isThere = false;

			// Which way it faces
			Vec2 normal = { 0.0f, 0.0f };

			// Whether they push against it rather than slide along it, and the way the camera should face for it, straight at it
			// for the one and along it for the other
			bool isPushing = false;
			float view = 0.0f;

			// How long it has been touched, in seconds
			float time = 0.0f;
		};

		Wall wall;
	};
}
