#include "solar/platform/Input.hpp"

#include "platform/EventObservers.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <utility>

namespace solar::input
{
	namespace
	{
		// Set once a frame by whatever draws the UI, and read by callers deciding whether an
		// action should yield to it
		bool uiCapturesKeyboard = false;
		bool uiCapturesMouse = false;

		bool isIgnored = false;

		std::array<int, static_cast<size_t>(Key::COUNT_)> presses{};
		std::vector<Click> clicks;

		Vec2 scroll = { 0.0f, 0.0f };
		float pinch = 1.0f;

		SDL_Scancode ToScancode(Key in_key)
		{
			switch (in_key)
			{
			case Key::W:          return SDL_SCANCODE_W;
			case Key::A:          return SDL_SCANCODE_A;
			case Key::S:          return SDL_SCANCODE_S;
			case Key::D:          return SDL_SCANCODE_D;
			case Key::Q:          return SDL_SCANCODE_Q;
			case Key::E:          return SDL_SCANCODE_E;
			case Key::F:          return SDL_SCANCODE_F;
			case Key::Z:          return SDL_SCANCODE_Z;
			case Key::X:          return SDL_SCANCODE_X;
			case Key::F1:         return SDL_SCANCODE_F1;
			case Key::F11:        return SDL_SCANCODE_F11;
			case Key::GRAVE:      return SDL_SCANCODE_GRAVE;
			case Key::SPACE:      return SDL_SCANCODE_SPACE;
			case Key::LEFT_SHIFT: return SDL_SCANCODE_LSHIFT;
			case Key::LEFT_CTRL:  return SDL_SCANCODE_LCTRL;
			case Key::LEFT_ALT:   return SDL_SCANCODE_LALT;
			case Key::LEFT:       return SDL_SCANCODE_LEFT;
			case Key::RIGHT:      return SDL_SCANCODE_RIGHT;
			case Key::UP:         return SDL_SCANCODE_UP;
			case Key::DOWN:       return SDL_SCANCODE_DOWN;
			case Key::NUM_1:      return SDL_SCANCODE_1;
			case Key::NUM_2:      return SDL_SCANCODE_2;
			case Key::NUM_3:      return SDL_SCANCODE_3;
			case Key::NUM_4:      return SDL_SCANCODE_4;
			case Key::NUM_5:      return SDL_SCANCODE_5;
			case Key::NUM_6:      return SDL_SCANCODE_6;
			case Key::NUM_7:      return SDL_SCANCODE_7;
			case Key::NUM_8:      return SDL_SCANCODE_8;
			case Key::NUM_9:      return SDL_SCANCODE_9;
			case Key::NUM_0:      return SDL_SCANCODE_0;
			case Key::COUNT_:     break;
			}

			return SDL_SCANCODE_UNKNOWN;
		}

		void AddClick(const SDL_MouseButtonEvent& in_event)
		{
			const Vec2 position = { in_event.x, in_event.y };

			switch (in_event.button)
			{
			case SDL_BUTTON_LEFT:   clicks.push_back({ MouseButton::LEFT, position }); break;
			case SDL_BUTTON_MIDDLE: clicks.push_back({ MouseButton::MIDDLE, position }); break;
			case SDL_BUTTON_RIGHT:  clicks.push_back({ MouseButton::RIGHT, position }); break;
			default: break;
			}
		}

		void ObserveEvent(const SDL_Event& in_event)
		{
			if (isIgnored)
			{
				return;
			}

			if (in_event.type == SDL_EVENT_MOUSE_WHEEL)
			{
				// Natural scrolling reverses what the device reports, so undo it and every caller sees
				// the same direction for the same gesture
				const float direction = in_event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0f : 1.0f;

				scroll.x += in_event.wheel.x * direction;
				scroll.y += in_event.wheel.y * direction;
				return;
			}

			if (in_event.type == SDL_EVENT_PINCH_UPDATE)
			{
				pinch *= in_event.pinch.scale;
				return;
			}

			if (in_event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
			{
				AddClick(in_event.button);
				return;
			}

			if (in_event.type != SDL_EVENT_KEY_DOWN || in_event.key.repeat)
			{
				return;
			}

			for (size_t key = 0; key < presses.size(); ++key)
			{
				if (ToScancode(static_cast<Key>(key)) == in_event.key.scancode)
				{
					++presses[key];
				}
			}
		}

		SDL_MouseButtonFlags ToButtonMask(MouseButton in_button)
		{
			switch (in_button)
			{
			case MouseButton::LEFT:   return SDL_BUTTON_LMASK;
			case MouseButton::MIDDLE: return SDL_BUTTON_MMASK;
			case MouseButton::RIGHT:  return SDL_BUTTON_RMASK;
			case MouseButton::COUNT_: break;
			}

			return 0;
		}
	}

	void Initialize()
	{
		AddEventObserver(ObserveEvent);
	}

	void Shutdown()
	{
		RemoveEventObserver(ObserveEvent);
	}

	void SetIgnored(bool in_isIgnored)
	{
		isIgnored = in_isIgnored;

		// Whatever came before was meant for something else
		presses = {};
		clicks.clear();
		scroll = { 0.0f, 0.0f };
		pinch = 1.0f;
	}

	int ConsumePresses(Key in_key)
	{
		const size_t index = static_cast<size_t>(in_key);

		if (index >= presses.size())
		{
			return 0;
		}

		const int count = presses[index];
		presses[index] = 0;

		return count;
	}

	std::vector<Click> ConsumeClicks()
	{
		return std::exchange(clicks, {});
	}

	void SetUiCapture(bool in_keyboard, bool in_mouse)
	{
		uiCapturesKeyboard = in_keyboard;
		uiCapturesMouse = in_mouse;
	}

	bool IsUiCapturingKeyboard()
	{
		return uiCapturesKeyboard;
	}

	bool IsUiCapturingMouse()
	{
		return uiCapturesMouse;
	}

	bool IsKeyDown(Key in_key)
	{
		const bool* keyStates = SDL_GetKeyboardState(nullptr);

		return isIgnored == false && keyStates[ToScancode(in_key)];
	}

	bool IsMouseButtonDown(MouseButton in_button)
	{
		return isIgnored == false && (SDL_GetMouseState(nullptr, nullptr) & ToButtonMask(in_button)) != 0;
	}

	Vec2 ConsumeMouseDelta()
	{
		float deltaX = 0.0f;
		float deltaY = 0.0f;

		SDL_GetRelativeMouseState(&deltaX, &deltaY);

		return isIgnored ? Vec2(0.0f, 0.0f) : Vec2(deltaX, deltaY);
	}

	Vec2 ConsumeScroll()
	{
		const Vec2 result = scroll;
		scroll = { 0.0f, 0.0f };

		return result;
	}

	float ConsumePinch()
	{
		const float result = pinch;
		pinch = 1.0f;

		return result;
	}

	Vec2 GetCursorPosition()
	{
		float x = 0.0f;
		float y = 0.0f;

		SDL_GetMouseState(&x, &y);

		return { x, y };
	}

	bool IsCursorInWindow()
	{
		return isIgnored == false && SDL_GetMouseFocus() != nullptr;
	}
}
