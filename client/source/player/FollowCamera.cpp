#include "player/FollowCamera.hpp"

#include "player/Steering.hpp"
#include "solar/core/Spring.hpp"

#include <algorithm>
#include <cmath>

namespace solar::player
{
	namespace
	{
		// Roughly chest height on a person, which is what it looks at and turns around
		constexpr float targetHeight = 0.9f;

		// Metres of height in view, and pitch, so it never lays the view flat or looks straight down
		constexpr float minExtent = 3.0f;
		constexpr float maxExtent = 48.0f;
		constexpr float minPitch = -75.0f;
		constexpr float maxPitch = 10.0f;

		// The camera comes down no lower than this over the player's feet, in metres. Past that it only tilts up from there
		constexpr float lowestCamera = 0.6f;

		// How fast keys turn and tilt it in degrees a second, and how quickly they get up to that, per second. It starts and
		// stops in about a tenth of a second rather than with a jolt
		constexpr Vec2 keyTurnSpeed = { 120.0f, 45.0f };
		constexpr float keyResponse = 20.0f;

		// How quickly it springs back from a look around, tilts and follows the player up and down, per second
		constexpr float lookRate = 12.0f;
		constexpr float pitchRate = 14.0f;
		constexpr float heightRate = 12.0f;

		// How far somebody jumps, in metres, before it goes up with them. An ordinary jump on the spot leaves the view alone
		constexpr double jumpRoom = 1.3;

		// How quickly the view slides, per second. Ahead of the player it is slow, so a few steps to one side barely move it, and
		// towards the cursor quick enough to feel attached to the hand
		constexpr float lookAheadRate = 3.0f;
		constexpr float cursorLeanRate = 9.0f;

		// The speed in metres per second that slides it all the way ahead, between a walk and a sprint
		constexpr float fullLookAheadSpeed = 6.0f;

		// How far the cursor moves from the middle before the view leans, where 1 is the top or bottom edge
		constexpr float cursorLeanDeadZone = 0.25f;

		// The furthest both slides together take the player from the middle, as a fraction of the height in view
		constexpr float maxSlide = 0.35f;

		// How many seconds of the keys turning it are looked ahead at, and how many degrees apart
		constexpr float keysAhead = 0.4f;
		constexpr float passStep = 6.0f;

		// Moves the angle off the grid lines by the offset, and less so the nearer it is to a diagonal
		float MoveOffGrid(float in_yaw, float in_offset)
		{
			return in_yaw + in_offset * (1.0f - std::fabs(std::remainder(in_yaw, 90.0f)) / 45.0f);
		}
	}

	void FollowCamera::Reset(const FollowCameraSettings& in_settings)
	{
		pitch = in_settings.pitchDegrees;
		look = {};
		isLooking = false;
		keySpeed = { 0.0f, 0.0f };
		hasHeight = false;
	}

	void FollowCamera::EndLook(Steering& inout_steering)
	{
		inout_steering.TakeOver(look.value.x, look.speed.x);
		look.value.x = 0.0f;
		look.speed.x = 0.0f;
		isLooking = false;
	}

	void FollowCamera::SetOff(Steering& inout_steering, const FollowCameraSettings& in_settings)
	{
		if (isLooking == false)
		{
			return;
		}

		// A camera that stays put is left exactly where it is
		const bool isFollowing = in_settings.swingsBehind && in_settings.walkAlongGrid == false;

		inout_steering.TurnBehindLook(look.value.x, isFollowing && in_settings.restsOnEightWays);
		EndLook(inout_steering);
	}

	void FollowCamera::LookAround(const CameraInput& in_input, Steering& inout_steering, FollowCameraSettings& inout_settings, float in_deltaTime)
	{
		const bool isTurningByKey = in_input.turn != Vec2(0.0f, 0.0f);

		// It stays where it was let go for as long as that is wanted
		bool isHeld = isLooking && inout_settings.looksStay;

		if (in_input.isDragging && inout_settings.dragSpringsBack)
		{
			look.value += in_input.drag;
			look.speed = { 0.0f, 0.0f };
			isHeld = true;
		}
		else if (in_input.isDragging)
		{
			// Followed exactly, so the view stays under the hand
			inout_steering.TurnFreely(in_input.drag.x);
			inout_settings.pitchDegrees += in_input.drag.y;
			pitch += in_input.drag.y;
		}

		keySpeed += (in_input.turn * keyTurnSpeed - keySpeed) * (1.0f - std::exp(-keyResponse * in_deltaTime));

		if (inout_settings.arrowsSpringBack == false)
		{
			inout_steering.TurnFreely(keySpeed.x * in_deltaTime);
			inout_settings.pitchDegrees += keySpeed.y * in_deltaTime;
			pitch += keySpeed.y * in_deltaTime;
		}
		else if (isTurningByKey)
		{
			look.value += keySpeed * in_deltaTime;
			look.speed = keySpeed;
			isHeld = true;
		}
		else
		{
			// The spring has the speed now, so it slows down and turns back without a jolt
			keySpeed = { 0.0f, 0.0f };
		}

		isLooking = isHeld;

		inout_settings.pitchDegrees = glm::clamp(inout_settings.pitchDegrees, minPitch, maxPitch);
		pitch = glm::clamp(pitch, minPitch, maxPitch);
		pitch += (inout_settings.pitchDegrees - pitch) * (1.0f - std::exp(-pitchRate * in_deltaTime));

		if (isLooking == false)
		{
			StepSpring(look.value, look.speed, Vec2(0.0f, 0.0f), lookRate, in_deltaTime);
		}

		// It goes round as often as they like, and back by the short way
		look.value.x = std::remainder(look.value.x, 360.0f);
		look.value.y = glm::clamp(look.value.y, minPitch - pitch, maxPitch - pitch);
	}

	void FollowCamera::FollowHeight(const Subject& in_subject, float in_deltaTime)
	{
		const double feet = in_subject.position.y;

		// It keeps to the ground they jumped from until they land on something else, fall below it or get too far above it
		if (in_subject.character.isJumping)
		{
			heightWanted = glm::clamp(heightWanted, feet - jumpRoom, feet);
		}
		else
		{
			heightWanted = feet;
		}

		if (hasHeight == false)
		{
			heightWanted = feet;
			height = feet;
			heightSpeed = 0.0f;
			hasHeight = true;
		}

		// Measured from where it is going, so it is as exact far from the origin
		float away = static_cast<float>(height - heightWanted);
		StepSpring(away, heightSpeed, 0.0f, heightRate, in_deltaTime);
		height = heightWanted + away;
	}

	Vec2 FollowCamera::Slide(const CameraInput& in_input, const DVec3& in_velocity, float in_yaw, const FollowCameraSettings& in_settings, float in_deltaTime)
	{
		Vec2 ahead = { 0.0f, 0.0f };
		Vec2 lean = { 0.0f, 0.0f };

		if (in_settings.lookAhead)
		{
			const float x = static_cast<float>(in_velocity.x);
			const float z = static_cast<float>(in_velocity.z);

			ahead = Vec2(x * glm::cos(in_yaw) + z * glm::sin(in_yaw), x * glm::sin(in_yaw) - z * glm::cos(in_yaw)) / fullLookAheadSpeed;
			ahead *= in_settings.lookAheadStrength / std::max(glm::length(ahead), 1.0f);
		}

		const float reach = glm::length(in_input.cursor);

		if (in_settings.cursorLean && reach > cursorLeanDeadZone)
		{
			const float amount = std::min((reach - cursorLeanDeadZone) / (1.0f - cursorLeanDeadZone), 1.0f);
			lean = in_input.cursor * (amount * in_settings.cursorLeanStrength / reach);
		}

		StepSpring(lookAhead.value, lookAhead.speed, ahead, lookAheadRate, in_deltaTime);
		StepSpring(cursorLean.value, cursorLean.speed, lean, cursorLeanRate, in_deltaTime);

		const Vec2 slide = lookAhead.value + cursorLean.value;

		return slide * (maxSlide / std::max(glm::length(slide), maxSlide));
	}

	void FollowCamera::Update(const CameraInput& in_input, const Subject& in_subject, Steering& inout_steering, FollowCameraSettings& inout_settings, float in_deltaTime, float in_alpha)
	{
		inout_settings.extent = glm::clamp(inout_settings.extent * in_input.zoom, minExtent, maxExtent);
		inout_settings.fovYDegrees = glm::clamp(inout_settings.fovYDegrees, 1.0f, 90.0f);

		if (in_input.steps != 0)
		{
			inout_steering.TurnBySteps(in_input.steps, inout_settings.turnStepDegrees);
			EndLook(inout_steering);
		}

		LookAround(in_input, inout_steering, inout_settings, in_deltaTime);
		FollowHeight(in_subject, in_deltaTime);

		const float facing = inout_steering.GetView(in_alpha);
		const float drawnYaw = facing + look.value.x;
		const float drawnPitch = pitch + look.value.y;
		const float yaw = glm::radians(drawnYaw);

		// Slid along the ground. Seen at a slant, a metre away from the camera covers less of the screen than a metre across it,
		// so it goes further that way to look the same, up to twice as far
		const Vec2 slide = Slide(in_input, in_subject.character.velocity, yaw, inout_settings, in_deltaTime) * inout_settings.extent;
		const float along = slide.y / std::max(glm::sin(glm::radians(-drawnPitch)), 0.5f);

		const Vec3 target = {
			static_cast<float>(in_subject.position.x) + glm::cos(yaw) * slide.x + glm::sin(yaw) * along,
			static_cast<float>(height) + targetHeight,
			static_cast<float>(in_subject.position.z) + glm::sin(yaw) * slide.x - glm::cos(yaw) * along,
		};

		const float distance = OrbitDistanceForExtent(inout_settings.extent, glm::radians(inout_settings.fovYDegrees));
		const float lowestPitch = glm::degrees(std::asin(glm::clamp((targetHeight - lowestCamera) / distance, 0.0f, 1.0f)));

		const auto place = [&](float in_yaw, float in_pitch)
		{
			Camera placed = MakeOrbitCamera(target, MoveOffGrid(in_yaw, inout_settings.turnOffsetDegrees), std::min(in_pitch, lowestPitch), distance, inout_settings.fovYDegrees);
			placed.pitch = glm::radians(in_pitch);

			return placed;
		};

		camera = place(drawnYaw, drawnPitch);

		// A look around counts for as long as it is held, and is as good as over once it is let go
		const Vec2 held = isLooking ? look.value : Vec2(0.0f, 0.0f);
		const float settledPitch = glm::clamp(inout_settings.pitchDegrees + held.y, minPitch, maxPitch);
		settled = place(inout_steering.GetRest() + held.x, settledPitch);

		const float ahead = isLooking ? keySpeed.x * keysAhead : 0.0f;
		const float sweep = inout_steering.GetTurnAhead() + held.x - look.value.x + ahead;
		const int passCount = static_cast<int>(std::ceil(std::fabs(sweep) / passStep));

		passes.clear();

		for (int pass = 1; pass <= passCount; ++pass)
		{
			const float share = static_cast<float>(pass) / static_cast<float>(passCount);
			const Vec3 at = place(drawnYaw + sweep * share, drawnPitch + (settledPitch - drawnPitch) * share).position;

			passes.push_back({ at.x, at.y, at.z });
		}
	}
}
