#include "modules/ModuleBuilder.hpp"

// The build command and its folders only exist in builds that have a source tree to rebuild from
#if SOLAR_MODULE_REBUILD_ENABLED

	#include "solar/core/Filesystem.hpp"
	#include "solar/core/Log.hpp"

	#include <SDL3/SDL.h>

	#include <algorithm>

namespace solar
{
	namespace
	{
		// About four times a second at 60 ticks a second, the same as the other file watchers
		constexpr int ticksBetweenPolls = 15;

		// Everything a module build reads from. Modules are built against the engine's headers and the SDK,
		// so changing either has to rebuild them all
		constexpr const char* watchedFolders[] = {
			SOLAR_SOURCE_DIR "mods",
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
	}

	ModuleBuilder::~ModuleBuilder()
	{
		if (worker.joinable())
		{
			worker.join();
		}
	}

	void ModuleBuilder::Initialize()
	{
		// A failure leaves the time at zero, so the first poll that can read the sources treats them as
		// changed and builds once, which is harmless
		(void)GetNewestSourceTime(builtTime);
		lastSeenTime = builtTime;
	}

	void ModuleBuilder::Update()
	{
		if (isBuilding && isFinished.load(std::memory_order_acquire))
		{
			FinishBuild();
		}

		// Anything saved during a build is noticed by the first poll after it, so nothing is missed
		if (isBuilding || ++ticksSincePoll < ticksBetweenPolls)
		{
			return;
		}

		ticksSincePoll = 0;

		int64_t time = 0;

		if (GetNewestSourceTime(time) != Error::NONE)
		{
			return;
		}

		// Built only once the sources have stopped changing, so saving several files in a row, or an
		// editor that writes a file in steps, starts one build rather than several
		const bool settled = time != builtTime && time == lastSeenTime;

		lastSeenTime = time;

		if (settled)
		{
			builtTime = time;
			StartBuild();
		}
	}

	void ModuleBuilder::StartBuild()
	{
		SOLAR_LOG_INFO(MODULES, "Module source changed, rebuilding");

		isBuilding = true;
		isFinished.store(false, std::memory_order_relaxed);
		startedAt = std::chrono::steady_clock::now();

		worker = std::thread([this]
		{
			RunBuild();
			isFinished.store(true, std::memory_order_release);
		});
	}

	void ModuleBuilder::RunBuild()
	{
		// The module build is a plain Ninja build using wasi-sdk's compiler, so it runs the same from a
		// game started by Visual Studio, by another editor or by hand
		// Through the same locked script as the main build, so this waits rather than colliding when
		// Visual Studio is building the modules at the same moment
		const char* arguments[] = {
			SOLAR_CMAKE_COMMAND,
			"-DBUILD_DIR=" SOLAR_MODULE_BUILD_DIR,
			"-P",
			SOLAR_SOURCE_DIR "mods/BuildLocked.cmake",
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
			couldStart = false;
			output = SDL_GetError();
			return;
		}

		couldStart = true;

		// Blocks until the build has finished, which is why this is on its own thread
		size_t bytes = 0;
		void* data = SDL_ReadProcess(process, &bytes, &exitCode);

		if (data != nullptr)
		{
			output.assign(static_cast<const char*>(data), bytes);
			SDL_free(data);
		}

		SDL_DestroyProcess(process);
	}

	void ModuleBuilder::FinishBuild()
	{
		worker.join();
		isBuilding = false;

		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt).count();

		// Ninja ends its output with a newline, which would leave a blank line in the log
		while (output.empty() == false && (output.back() == '\n' || output.back() == '\r'))
		{
			output.pop_back();
		}

		if (couldStart == false)
		{
			SOLAR_LOG_ERR(MODULES, "Could not run the module build: {}", output);
		}
		else if (exitCode != 0)
		{
			SOLAR_LOG_ERR(MODULES, "Module build failed after {:.1f} s\n{}", seconds, output);
		}
		else
		{
			// What it built is not worth printing. The reload that follows says which modules changed
			SOLAR_LOG_INFO(MODULES, "Modules rebuilt in {:.1f} s", seconds);
		}

		output.clear();
	}
}

#endif
