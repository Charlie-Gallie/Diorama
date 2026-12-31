#include "modules/ModuleBuilder.hpp"

// The build command and its folders only exist in builds that have a source tree to rebuild from
#if SOLAR_MODULE_REBUILD_ENABLED

	#include "solar/core/Filesystem.hpp"
	#include "solar/core/Log.hpp"

	#include <SDL3/SDL.h>

	#include <algorithm>
	#include <chrono>
	#include <condition_variable>
	#include <cstdint>
	#include <mutex>
	#include <stop_token>
	#include <string>

namespace solar
{
	namespace
	{
		constexpr std::chrono::milliseconds pollInterval(250);

		// Everything a module build reads from. Modules are built against the engine's headers and the SDK,
		// so changing either has to rebuild them all
		constexpr const char* watchedFolders[] = {
			SOLAR_SOURCE_DIR "game",
			SOLAR_SOURCE_DIR "sdk",
			SOLAR_SOURCE_DIR "engine/include",
		};

		Error GetNewestSourceTime(int64_t& out_time)
		{
			int64_t newest = 0;

			for (const char* folder : watchedFolders)
			{
				int64_t time = 0;

				if (filesystem::GetNewestModifiedTime(folder, time) != Error::NONE)
				{
					return Error::FILESYSTEM_FAILURE;
				}

				newest = std::max(newest, time);
			}

			out_time = newest;

			return Error::NONE;
		}

		void Build()
		{
			SOLAR_LOG_INFO(MODULES, "Module source changed, rebuilding");

			const auto startedAt = std::chrono::steady_clock::now();

			// The module build is a plain Ninja build using wasi-sdk's compiler, so it runs the same from a
			// game started by Visual Studio, by another editor or by hand
			// Through the same locked script as the main build, so this waits rather than colliding when
			// Visual Studio is building the modules at the same moment
			const char* arguments[] = {
				SOLAR_CMAKE_COMMAND,
				"-DBUILD_DIR=" SOLAR_MODULE_BUILD_DIR,
				"-P",
				SOLAR_SOURCE_DIR "game/BuildLocked.cmake",
				nullptr,
			};

			const SDL_PropertiesID properties = SDL_CreateProperties();
			SDL_SetPointerProperty(properties, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void*>(arguments));
			SDL_SetNumberProperty(properties, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);

			// Compiler errors and CMake errors arrive on different streams, and both are worth seeing
			SDL_SetBooleanProperty(properties, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);

			SDL_Process* process = SDL_CreateProcessWithProperties(properties);
			SDL_DestroyProperties(properties);

			if (process == nullptr)
			{
				SOLAR_LOG_ERR(MODULES, "Could not run the module build: {}", SDL_GetError());
				return;
			}

			// Blocks until the build has finished
			std::string output;
			int exitCode = 0;
			size_t bytes = 0;
			void* data = SDL_ReadProcess(process, &bytes, &exitCode);

			if (data != nullptr)
			{
				output.assign(static_cast<const char*>(data), bytes);
				SDL_free(data);
			}

			SDL_DestroyProcess(process);

			const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt).count();

			// Ninja ends its output with a newline, which would leave a blank line in the log
			while (output.empty() == false && (output.back() == '\n' || output.back() == '\r'))
			{
				output.pop_back();
			}

			if (exitCode != 0)
			{
				SOLAR_LOG_ERR(MODULES, "Module build failed after {:.1f} s\n{}", seconds, output);
			}
			else
			{
				// What it built is not worth printing. The reload that follows says which modules changed
				SOLAR_LOG_INFO(MODULES, "Modules rebuilt in {:.1f} s", seconds);
			}
		}

		// in_builtTime is the newest source time that is already built
		void Watch(const std::stop_token& in_stop, int64_t in_builtTime)
		{
			int64_t builtTime = in_builtTime;
			int64_t lastSeenTime = in_builtTime;

			std::mutex mutex;
			std::condition_variable_any stopped;
			std::unique_lock lock(mutex);

			const auto isStopping = [&in_stop]
			{
				return in_stop.stop_requested();
			};

			// Woken at once when the game closes, rather than at the end of the wait
			while (stopped.wait_for(lock, in_stop, pollInterval, isStopping) == false)
			{
				int64_t time = 0;

				if (GetNewestSourceTime(time) != Error::NONE)
				{
					continue;
				}

				// Built only once the sources have stopped changing, so saving several files in a row, or an
				// editor that writes a file in steps, starts one build rather than several
				const bool settled = time != builtTime && time == lastSeenTime;

				lastSeenTime = time;

				if (settled)
				{
					// Anything saved during the build is noticed by the first look after it, so nothing is missed
					builtTime = time;
					Build();
				}
			}
		}
	}

	void ModuleBuilder::Start()
	{
		// A failure leaves the time at zero, so the first look that can read the sources treats them as
		// changed and builds once, which is harmless
		int64_t builtTime = 0;
		(void)GetNewestSourceTime(builtTime);

		watcher = std::jthread([builtTime](const std::stop_token& in_stop)
		{
			Watch(in_stop, builtTime);
		});
	}
}

#endif
