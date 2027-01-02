#include "solar/platform/Window.hpp"

#include "solar/core/Log.hpp"

#include <SDL3/SDL.h>

namespace solar
{
Window::Window(SDL_Window* in_handle) :
	handle(in_handle)
{
}

Window::Window(Window&& in_other) noexcept :
	handle(in_other.handle)
{
	in_other.handle = nullptr;
}

Window& Window::operator=(Window&& in_other) noexcept
{
	if (this != &in_other)
	{
		if (handle != nullptr)
		{
			SDL_DestroyWindow(handle);
		}

		handle = in_other.handle;
		in_other.handle = nullptr;
	}

	return *this;
}

Window::~Window()
{
	if (handle != nullptr)
	{
		SDL_DestroyWindow(handle);
	}
}

void Window::SetRelativeMouseMode(bool in_enabled)
{
	if (SDL_SetWindowRelativeMouseMode(handle, in_enabled) == false)
	{
		SOLAR_LOG_WARN(PLATFORM, "Failed to set relative mouse mode: {}", SDL_GetError());
	}
}

void Window::SetTitle(const char* in_title)
{
	if (SDL_SetWindowTitle(handle, in_title) == false)
	{
		SOLAR_LOG_WARN(PLATFORM, "Couldn't change the window's title: {}", SDL_GetError());
	}
}

bool Window::IsMinimised() const
{
	return (SDL_GetWindowFlags(handle) & SDL_WINDOW_MINIMIZED) != 0;
}

void Window::GetSize(int& out_width, int& out_height) const
{
	out_width = 0;
	out_height = 0;

	SDL_GetWindowSize(handle, &out_width, &out_height);
}

void Window::SetFullscreen(bool in_enabled)
{
	if (SDL_SetWindowFullscreen(handle, in_enabled) == false)
	{
		SOLAR_LOG_WARN(PLATFORM, "Couldn't change whether the window is fullscreen: {}", SDL_GetError());
	}
}

bool Window::IsFullscreen() const
{
	return (SDL_GetWindowFlags(handle) & SDL_WINDOW_FULLSCREEN) != 0;
}

bool Window::WaitUntilRestored()
{
	SDL_PumpEvents();

	while (IsMinimised())
	{
		if (SDL_HasEvent(SDL_EVENT_QUIT))
		{
			return false;
		}

		SDL_Delay(16);
		SDL_PumpEvents();
	}

	return true;
}

Error Window::Construct(const char* in_title, int32_t in_width, int32_t in_height, bool in_isMaximised)
{
	handle = SDL_CreateWindow(
		in_title,
		static_cast<int>(in_width),
		static_cast<int>(in_height),
		SDL_WINDOW_RESIZABLE | (in_isMaximised ? SDL_WINDOW_MAXIMIZED : 0)
	);

	if (handle == nullptr)
	{
		SOLAR_LOG_FATAL(
			PLATFORM,
			"Couldn't create SDL window: {}", SDL_GetError()
		);

		return solar::Error::PLATFORM_FAILURE;
	}

	return Error::NONE;
}
}
