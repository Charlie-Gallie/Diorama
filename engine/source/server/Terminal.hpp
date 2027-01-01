#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace solar
{
	// Reads what is typed where the server was started, or what is piped into it, without ever holding the server up
	class Terminal
	{
	public:
		Terminal();

		Terminal(const Terminal&) = delete;
		Terminal& operator=(const Terminal&) = delete;

		// The lines since the last call
		std::vector<std::string> TakeLines();

	private:
		struct Shared
		{
			std::mutex mutex;
			std::vector<std::string> lines;
		};

		static void Read(const std::shared_ptr<Shared>& in_shared);

		// The thread's as well, as it may still be waiting for somebody to type when this goes, and there is no good way to
		// have it stop. The process ending is what does
		std::shared_ptr<Shared> shared;
	};
}
