#include "solar/core/Assert.hpp"

#include "solar/text/Format.hpp"

#include <SDL3/SDL.h>

#if defined(_WIN32)
	#define WIN32_LEAN_AND_MEAN
	#define NOMINMAX
	#include <windows.h>
#endif

#include <atomic>
#include <cstdlib>
#include <string>

namespace solar::assertion
{
	namespace
	{
		std::atomic<bool> showsMessageBox = true;
	}

	void DisableMessageBox()
	{
		showsMessageBox = false;

#if defined(_MSC_VER)
		// Aborting shows one of its own in a debug build
		_set_abort_behavior(0, _WRITE_ABORT_MSG);
#endif
	}

	void Fail(const char* in_condition, const log::Location& in_location, std::string_view in_message)
	{
		const std::string message = text::Format("Assertion failed: {} - {}", in_condition, in_message);

		// Fatal is flushed as it is written, so this survives the abort below
		log::Write(log::Category::CORE, log::Level::FATAL, in_location, message);

#if defined(_WIN32)
		if (IsDebuggerPresent())
		{
			__debugbreak();
		}
		else
#endif
		if (showsMessageBox)
		{
			SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Assertion failed", message.c_str(), nullptr);
		}

		std::abort();
	}
}
