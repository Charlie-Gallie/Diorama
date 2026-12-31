#include "player/Controls.hpp"

#include "solar/platform/Input.hpp"
#include "solar/platform/Window.hpp"

#include <cmath>

namespace solar::player
{
	namespace
	{
		// Degrees per pixel of mouse motion
		constexpr float dragSpeed = 0.14f;

		// How much one notch of a mouse wheel zooms, and Z and X per second. A trackpad sends fractions of a notch, so it zooms
		// smoothly by the same rule
		constexpr float zoomPerNotch = 0.12f;
		constexpr float zoomPerSecond = 1.5f;

		// Sideways scrolling, from a trackpad swipe or a tilting wheel, that makes one turn, and how long it may pause before
		// what is left over is forgotten
		constexpr float scrollPerTurn = 2.5f;
		constexpr float sidewaysScrollTimeout = 0.35f;

		float GetHeld(input::Key in_plus, input::Key in_minus)
		{
			return (input::IsKeyDown(in_plus) ? 1.0f : 0.0f) - (input::IsKeyDown(in_minus) ? 1.0f : 0.0f);
		}
	}

	Controls::Walk Controls::SampleWalk(bool in_isListening)
	{
		const auto sample = [](input::Key in_key)
		{
			return WalkKey{ .presses = input::ConsumePresses(in_key), .isHeld = input::IsKeyDown(in_key) };
		};

		const WalkKeys keys = {
			.forward = sample(input::Key::W),
			.back = sample(input::Key::S),
			.right = sample(input::Key::D),
			.left = sample(input::Key::A),
		};

		const WalkKey jump = sample(input::Key::SPACE);

		if (in_isListening == false)
		{
			return {};
		}

		return {
			.keys = keys,
			.isJumping = jump.IsDown(),
			.isSprinting = input::IsKeyDown(input::Key::LEFT_SHIFT),
		};
	}

	CameraInput Controls::SampleCamera(const Window& in_window, const Vec2& in_mouseDelta, bool in_isCursorHidden, float in_deltaTime)
	{
		const bool isMouseFree = input::IsUiCapturingMouse() == false;

		// Read every frame whoever has the keyboard or the mouse, so nothing done to a panel is saved up
		const int stepsRight = input::ConsumePresses(input::Key::E);
		const int stepsLeft = input::ConsumePresses(input::Key::Q);
		const Vec2 scroll = input::ConsumeScroll();
		const float pinch = input::ConsumePinch();

		CameraInput asked;

		// Holding Alt turns the camera by moving the mouse or a finger on a trackpad. A middle drag does the same with the cursor
		// showing, and carries on over a panel once it has started
		isDragging = in_isCursorHidden || (input::IsMouseButtonDown(input::MouseButton::MIDDLE) && (isDragging || isMouseFree));
		asked.isDragging = isDragging;
		asked.drag = isDragging ? in_mouseDelta * Vec2(dragSpeed, -dragSpeed) : Vec2(0.0f, 0.0f);

		if (input::IsUiCapturingKeyboard() == false)
		{
			// E and the right arrow swing the camera round to the right of the player, which is a smaller yaw. Up lifts it higher,
			// so it looks down more steeply
			asked.steps = stepsLeft - stepsRight;
			asked.turn = { GetHeld(input::Key::LEFT, input::Key::RIGHT), GetHeld(input::Key::DOWN, input::Key::UP) };
			asked.zoom = std::exp(GetHeld(input::Key::X, input::Key::Z) * zoomPerSecond * in_deltaTime);
		}

		if (isMouseFree)
		{
			asked.zoom *= std::exp(-scroll.y * zoomPerNotch) / (pinch > 0.0f ? pinch : 1.0f);

			// A swipe sideways builds up until it is enough for one turn, so a little drift while scrolling never turns the camera
			sinceSidewaysScroll = scroll.x != 0.0f ? 0.0f : sinceSidewaysScroll + in_deltaTime;
			sidewaysScroll = sinceSidewaysScroll > sidewaysScrollTimeout ? 0.0f : sidewaysScroll + scroll.x;

			if (std::fabs(sidewaysScroll) >= scrollPerTurn)
			{
				asked.steps += sidewaysScroll > 0.0f ? 1 : -1;
				sidewaysScroll = 0.0f;
			}
		}

		int width = 0;
		int height = 0;
		in_window.GetSize(width, height);

		if (isDragging == false && isMouseFree && height > 0)
		{
			const Vec2 at = input::GetCursorPosition();
			const Vec2 size = { static_cast<float>(width), static_cast<float>(height) };

			cursor = input::IsCursorInWindow() ? Vec2(2.0f * at.x - size.x, size.y - 2.0f * at.y) / size.y : Vec2(0.0f, 0.0f);
		}

		asked.cursor = cursor;

		return asked;
	}

	void Controls::IgnoreCamera()
	{
		(void)input::ConsumePresses(input::Key::Q);
		(void)input::ConsumePresses(input::Key::E);
		(void)input::ConsumeScroll();
		(void)input::ConsumePinch();

		isDragging = false;
		sidewaysScroll = 0.0f;
	}
}
