#include "Platform.hpp"

#include "solar/core/Log.hpp"

#include <SDL3/SDL.h>

#include <string_view>

namespace solar
{
	namespace
	{
		// Only what goes wrong gets this far, unless SDL is told otherwise
		void SDLCALL LogFromSdl(void*, int, SDL_LogPriority in_priority, const char* in_message)
		{
			if (in_priority >= SDL_LOG_PRIORITY_ERROR)
			{
				SOLAR_LOG_ERR(PLATFORM, "SDL: {}", std::string_view(in_message));
			}
			else if (in_priority == SDL_LOG_PRIORITY_WARN)
			{
				SOLAR_LOG_WARN(PLATFORM, "SDL: {}", std::string_view(in_message));
			}
			else
			{
				SOLAR_LOG_TRACE(PLATFORM, "SDL: {}", std::string_view(in_message));
			}
		}
	}

	Platform::~Platform()
	{
		if (isInitialized)
		{
			SDL_Quit();
		}
	}

	Error Platform::Initialize(Subsystem in_subsystem)
	{
		SDL_SetLogOutputFunction(LogFromSdl, nullptr);

		SDL_InitFlags initFlags = 0;

		if (HasFlag(in_subsystem, Subsystem::VIDEO)) initFlags |= SDL_INIT_VIDEO;
		if (HasFlag(in_subsystem, Subsystem::AUDIO)) initFlags |= SDL_INIT_AUDIO;
		if (HasFlag(in_subsystem, Subsystem::GAMEPAD)) initFlags |= SDL_INIT_GAMEPAD;

		bool sdlInitialized = SDL_Init(initFlags);

		if (sdlInitialized == false)
		{
			SOLAR_LOG_FATAL(
				PLATFORM,
				"Couldn't initialize SDL: {}", SDL_GetError()
			);

			return Error::PLATFORM_FAILURE;
		}

		isInitialized = true;

		return Error::NONE;
	}
}
