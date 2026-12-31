#pragma once

#include "solar/core/Math.hpp"

namespace solar
{
	struct Camera
	{
		Vec3 position = { 0.0f, 0.0f, 0.0f };

		float yaw = 0.0f;
		float pitch = 0.0f;

		float fovY = glm::radians(30.0f);
	};

	// Default has camera looking down -Z
	struct CameraBasis
	{
		Vec3 right = { 1.0f, 0.0f, 0.0f };
		Vec3 up = { 0.0f, 1.0f, 0.0f };
		Vec3 forward = { 0.0f, 0.0f, -1.0f };
	};

	inline CameraBasis GetCameraBasis(const Camera& in_camera)
	{
		const float sinYaw = glm::sin(in_camera.yaw);
		const float cosYaw = glm::cos(in_camera.yaw);
		const float sinPitch = glm::sin(in_camera.pitch);
		const float cosPitch = glm::cos(in_camera.pitch);

		CameraBasis basis;

		basis.forward = {
			sinYaw * cosPitch,
			sinPitch,
			-cosYaw * cosPitch
		};

		const Vec3 worldUp = { 0.0f, 1.0f, 0.0f };
		basis.right = normalize(cross(basis.forward, worldUp));

		basis.up = cross(basis.right, basis.forward);

		return basis;
	}

	// How far back a camera has to sit for a given vertical extent to fill the view.
	// Field of view is an angle, so the extent a camera covers is set by where it is, which is the
	// relationship this inverts.
	inline float OrbitDistanceForExtent(float in_extent, float in_fovY)
	{
		return (in_extent * 0.5f) / glm::tan(in_fovY * 0.5f);
	}

	// A camera looking at a point from a given direction and distance.
	// Both the debug presets and the eventual gameplay camera are orbits around a target.
	inline Camera MakeOrbitCamera(
		const Vec3& in_target,
		float in_yawDegrees,
		float in_pitchDegrees,
		float in_distance,
		float in_fovYDegrees
	)
	{
		Camera camera;
		camera.yaw = glm::radians(in_yawDegrees);
		camera.pitch = glm::radians(in_pitchDegrees);
		camera.fovY = glm::radians(in_fovYDegrees);

		// The basis only depends on the angles, so forward is known before the
		// position is, and the position is just a step backwards along it
		camera.position = in_target - GetCameraBasis(camera).forward * in_distance;

		return camera;
	}

	// The camera that follows the player, an orbit around them. Walking turns it to any angle, while Q and E go from one of eight
	// to the next, which line up with streets and walls
	struct FollowCameraSettings
	{
		// Where it is at rest, or on its way to
		float yawDegrees = 45.0f;
		float pitchDegrees = -18.5f;

		// Metres of height in view
		float extent = 9.0f;
		float fovYDegrees = 24.0f;

		// How far Q, E and a sideways swipe turn
		float turnStepDegrees = 45.0f;

		// Looking exactly along the grid lines every block edge and shadow lines up with the pixels,
		// which reads as unnatural, so those steps can sit this far off them. Diagonals stay exact
		float turnOffsetDegrees = 0.0f;

		// W, A, S and D each walk along one grid line, so a street or a corridor takes one key, rather than going by the
		// camera exactly
		bool walkAlongGrid = false;

		// Once the player walks some other way than the camera faces, it comes round behind them. Not when they walk along the
		// grid, as that goes by the camera
		bool swingsBehind = true;

		// How long A or D is pressed before it does, in seconds. Anything shorter is a step to one side
		float tapTime = 0.2f;

		// How fast they go round when A or D is held on, in degrees a second. It is slower with W as well, for a wider circle
		float turnSpeed = 280.0f;

		// Whether the camera only comes to rest on one of eight ways, 45 degrees apart, rather than wherever it had got to
		bool restsOnEightWays = false;

		// Somebody who runs along a wall or pushes against one is lined up with it
		bool alignToWalls = true;

		// Turning with the arrow keys, or by holding Alt or dragging with the middle button, is only a look around. The keys
		// go on walking the same way meanwhile, and the camera springs back once let go
		bool arrowsSpringBack = true;
		bool dragSpringsBack = true;

		// Such a look stays where it was let go until the player sets off some other way, rather than springing back at once
		bool looksStay = true;

		// Slides the view, never turning it, so what a key means on screen stays the same. Both strengths
		// are how far the player ends up from the middle, as a fraction of the height in view: ahead of
		// where they are walking at a full run, and towards a cursor at the top or bottom edge
		bool lookAhead = false;
		float lookAheadStrength = 0.15f;
		bool cursorLean = false;
		float cursorLeanStrength = 0.15f;

		// Opens up the building the player is in, and fades away whatever else hides them
		bool seeThrough = true;

		// How much is left standing of a wall right in front of that room, in metres
		float wallEdge = 0.25f;

		// How far past the ways out of an underground room can be made out, fading into the dark, in metres
		float seeAhead = 5.0f;

		// How strong a line is drawn round the floor of that room, from 0 for none to 1
		float roomOutline = 0.5f;
	};

	struct CameraPreset
	{
		const char* name = nullptr;
		const char* hint = nullptr;
		Camera camera;
	};
}
