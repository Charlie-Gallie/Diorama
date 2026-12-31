#pragma once

#include <thread>

namespace solar
{
	// Rebuilds modules when their source changes, so saving a file in any editor is all it takes to see
	// the change in a running game. Dev builds only, because it needs the source tree and the compiler.
	//
	// Looking for changes and waiting for a build both happen on a thread of their own, so the game never
	// waits for either. A build that succeeds writes new .wasm files, which ModuleRuntime notices and
	// reloads like any other change
	class ModuleBuilder
	{
	public:
		// Only what is saved from here on starts a build
		void Start();

	private:
		// Stopped and waited for when this goes, which takes as long as a build that is still running
		std::jthread watcher;
	};
}
