#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/core/Math.hpp"
#include "solar/render/Camera.hpp"
#include "solar/world/World.hpp"

#include <vector>

namespace solar::player
{
	class Steering;

	// What the keyboard, mouse and trackpad ask of the camera this frame, in terms of what they are for
	struct CameraInput
	{
		// Turning with the mouse, in degrees round and up. Holding on without moving counts too
		bool isDragging = false;
		Vec2 drag = { 0.0f, 0.0f };

		// Turning with keys, from -1 to 1 each
		Vec2 turn = { 0.0f, 0.0f };

		// Whole steps round, for Q and E and a sideways swipe
		int steps = 0;

		// How much more to fit in view, as a factor
		float zoom = 1.0f;

		// Where the cursor is from the middle, right and up, in halves of the window's height
		Vec2 cursor = { 0.0f, 0.0f };
	};

	// The camera that follows the player. Steering says which way it faces, and this adds what is not about walking: looking
	// around, zooming, the height it keeps to, and sliding the view
	class FollowCamera
	{
	public:
		// The player as they are drawn this frame, and whatever only changes in ticks
		struct Subject
		{
			DVec3 position;
			world::CharacterState character;
		};

		// The alpha is how far between the last two ticks this frame lands. Settings the player changes, such as the zoom, are
		// written back
		void Update(const CameraInput& in_input, const Subject& in_subject, Steering& inout_steering, FollowCameraSettings& inout_settings, float in_deltaTime, float in_alpha);

		// Lets go of a look around that was left where it was. The camera glides back from what is on the screen
		void EndLook(Steering& inout_steering);

		// For somebody about to walk from standing still. If the camera was left looking some other way, ahead becomes that way
		// rather than the one they faced before
		void SetOff(Steering& inout_steering, const FollowCameraSettings& in_settings);

		// Goes where the settings say at once
		void Reset(const FollowCameraSettings& in_settings);

		const Camera& GetCamera() const { return camera; }

		// Where it will be once it has finished a turn, and where it goes on the way there and soon after, so that what it would
		// go through can make way first
		const Camera& GetSettled() const { return settled; }
		const std::vector<DVec3>& GetPasses() const { return passes; }

	private:
		void LookAround(const CameraInput& in_input, Steering& inout_steering, FollowCameraSettings& inout_settings, float in_deltaTime);
		void FollowHeight(const Subject& in_subject, float in_deltaTime);

		// How far to slide the view, right and up the screen, as a fraction of the height in view
		Vec2 Slide(const CameraInput& in_input, const DVec3& in_velocity, float in_yaw, const FollowCameraSettings& in_settings, float in_deltaTime);

		// Something on its way to where it is wanted, starting and stopping gently
		struct Glide
		{
			Vec2 value = { 0.0f, 0.0f };
			Vec2 speed = { 0.0f, 0.0f };
		};

		Camera camera;
		Camera settled;
		std::vector<DVec3> passes;

		// Easing towards the pitch in the settings
		float pitch = -18.5f;

		// How far a look around has turned and tilted the camera from there, in degrees, and whether it stays
		Glide look;
		bool isLooking = false;

		// How fast keys are turning and tilting it, in degrees a second
		Vec2 keySpeed = { 0.0f, 0.0f };

		// The height of the ground it looks at the player over, and what it is easing towards
		float heightSpeed = 0.0f;
		double height = 0.0;
		double heightWanted = 0.0;
		bool hasHeight = false;

		// Kept along the screen rather than the world, so the player holds still on it while the camera turns
		Glide lookAhead;
		Glide cursorLean;
	};
}
