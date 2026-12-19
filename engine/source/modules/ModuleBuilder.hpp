#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

namespace solar
{
	// Rebuilds modules when their source changes, so saving a file in any editor is all it takes to see
	// the change in a running game. Dev builds only, because it needs the source tree and the compiler.
	//
	// The build runs as a separate process on a worker thread, so the game never waits for it. A build
	// that succeeds writes new .wasm files, which ModuleRuntime notices and reloads like any other change
	class ModuleBuilder
	{
	public:
		ModuleBuilder() = default;

		// Waits for a build that is still running, since the worker writes into this object
		~ModuleBuilder();

		ModuleBuilder(const ModuleBuilder&) = delete;
		ModuleBuilder& operator=(const ModuleBuilder&) = delete;

		// Records how the sources look now, so only changes from here on start a build
		void Initialize();

		// Called once a tick. Checks the sources a few times a second, starts a build once a change has
		// settled, and reports a build that has finished
		void Update();

	private:
		void StartBuild();
		void FinishBuild();

		// Runs on the worker thread
		void RunBuild();

		std::thread worker;
		bool isBuilding = false;

		// Set by the worker once everything below it has been written, so the main thread only reads
		// those after seeing this
		std::atomic<bool> isFinished = false;

		bool couldStart = false;
		int exitCode = 0;
		std::string output;

		std::chrono::steady_clock::time_point startedAt;

		// The newest source time that has been built, and the one seen at the last poll
		int64_t builtTime = 0;
		int64_t lastSeenTime = 0;
		int ticksSincePoll = 0;
	};
}
