#pragma once

#include "player/FollowCamera.hpp"
#include "player/WalkKeys.hpp"
#include "solar/core/Math.hpp"

namespace solar
{
	class Window;
}

namespace solar::player
{
	// Reads the keyboard, mouse and trackpad and says what they ask for. This is the one place that knows which key does what,
	// so a gamepad or keys that can be changed would go here
	class Controls
	{
	public:
		struct Walk
		{
			WalkKeys keys;
			bool isJumping = false;
			bool isSprinting = false;
		};

		// Once a tick, so a key that is pressed and let go between two frames is neither lost nor counted twice. Nothing is asked
		// for while it is not listening, and nothing is saved up for later either
		Walk SampleWalk(bool in_isListening);

		// Once a frame. The mouse motion is passed in, as the fly camera uses it too, and so is whether Alt has hidden the cursor
		CameraInput SampleCamera(const Window& in_window, const Vec2& in_mouseDelta, bool in_isCursorHidden, float in_deltaTime);

		// Forgets anything the camera's keys have saved up, while something else has them
		void IgnoreCamera();

		// Turning the camera with the mouse
		bool IsDragging() const { return isDragging; }

	private:
		bool isDragging = false;

		// Sideways scrolling not yet enough for a turn, so a swipe turns once rather than creeping, and how long since any
		// arrived, so a little left over does not count towards the next
		float sidewaysScroll = 0.0f;
		float sinceSidewaysScroll = 0.0f;

		// Kept while the cursor is over a panel or hidden, when it says nothing about where to look
		Vec2 cursor = { 0.0f, 0.0f };
	};
}
