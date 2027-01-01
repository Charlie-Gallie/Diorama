#pragma once

#include "solar/core/Math.hpp"

#include <vector>

namespace solar::input
{
	enum class Key
	{
		W,
		A,
		S,
		D,
		Q,
		E,
		F,
		Z,
		X,
		F1,
		F11,

		// Left of 1, whatever that types on this keyboard
		GRAVE,
		SPACE,
		LEFT_SHIFT,
		LEFT_CTRL,
		LEFT_ALT,
		LEFT,
		RIGHT,
		UP,
		DOWN,
		NUM_1,
		NUM_2,
		NUM_3,
		NUM_4,
		NUM_5,
		NUM_6,
		NUM_7,
		NUM_8,
		NUM_9,
		NUM_0,

		COUNT_
	};

	enum class MouseButton
	{
		LEFT,
		MIDDLE,
		RIGHT,

		COUNT_
	};

	bool IsKeyDown(Key in_key);
	bool IsMouseButtonDown(MouseButton in_button);

	// How many times the key went down since the last call for it, counted from events rather than
	// read from the current state, so a tap that starts and ends between two ticks is still seen.
	// Key repeat is not counted. One caller per key, since asking clears the count
	int ConsumePresses(Key in_key);

	// A mouse button going down, and where the cursor was at that moment, as GetCursorPosition gives it. By the time anybody
	// asks, it may have moved on
	struct Click
	{
		MouseButton button = MouseButton::LEFT;
		Vec2 position = { 0.0f, 0.0f };
	};

	// Every click since the last call, in the order they came. Counted from events like the presses of a key, so one that is
	// over before the next frame is still there. One caller per frame
	std::vector<Click> ConsumeClicks();

	// Starts counting presses and clicks. Called once, after the platform is up
	void Initialize();
	void Shutdown();

	// While ignored, nothing is ever held, pressed or moved, whatever is done to the window. For when something other than
	// whoever is at the keyboard is playing
	void SetIgnored(bool in_isIgnored);

	// Motion accumulated since the previous call (in pixels) so exactly one caller per frame.
	Vec2 ConsumeMouseDelta();

	// Scrolling since the previous call, positive up and to the right whichever way the system is set
	// to scroll. A wheel moves in whole notches, a trackpad in small fractions, so callers treat it as
	// continuous. One caller per frame
	Vec2 ConsumeScroll();

	// How much a trackpad pinch has scaled since the previous call, 1 for none, above 1 spreading the
	// fingers apart. One caller per frame
	float ConsumePinch();

	// Where the cursor is, in window coordinates from the top left. These are the units SDL measures the
	// window in, which are not always pixels
	Vec2 GetCursorPosition();

	// Whether the cursor is over the window. Once it leaves, its position stays wherever it was last seen
	bool IsCursorInWindow();

	// Whether a UI is currently taking input, so typing into a debug field does not also drive
	// the game. Recorded here rather than queried from the UI directly, because input is a
	// platform concern and must not know which UI happens to be on top.
	//
	// The queries do not gate IsKeyDown and IsMouseButtonDown, which stay honest reports of the
	// hardware. Whether a particular action should yield to the UI is the caller's decision -
	// starting a mouse look should, continuing one already underway should not
	void SetUiCapture(bool in_keyboard, bool in_mouse);

	bool IsUiCapturingKeyboard();
	bool IsUiCapturingMouse();
}
