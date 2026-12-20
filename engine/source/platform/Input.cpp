#include "solar/platform/Input.hpp"

#include "platform/EventObservers.hpp"

#include <SDL3/SDL.h>

#include <array>

namespace solar::input
{
	namespace
	{
		// Set once a frame by whatever draws the UI, and read by callers deciding whether an
		// action should yield to it
		bool uiCapturesKeyboard = false;
		bool uiCapturesMouse = false;

		std::array<int, static_cast<size_t>(Key::COUNT_)> presses{};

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
			case Key::SPACE:      return SDL_SCANCODE_SPACE;
			case Key::LEFT_SHIFT: return SDL_SCANCODE_LSHIFT;
			case Key::LEFT_CTRL:  return SDL_SCANCODE_LCTRL;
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

		void CountPress(const SDL_Event& in_event)
		{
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
		AddEventObserver(CountPress);
	}

	void Shutdown()
	{
		RemoveEventObserver(CountPress);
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

		return keyStates[ToScancode(in_key)];
	}

	bool IsMouseButtonDown(MouseButton in_button)
	{
		return (SDL_GetMouseState(nullptr, nullptr) & ToButtonMask(in_button)) != 0;
	}

	Vec2 ConsumeMouseDelta()
	{
		float deltaX = 0.0f;
		float deltaY = 0.0f;

		SDL_GetRelativeMouseState(&deltaX, &deltaY);

		return { deltaX, deltaY };
	}
}
