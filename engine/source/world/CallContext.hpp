#pragma once

#include "solar/world/Block.hpp"
#include "world/EntityStore.hpp"

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace solar::commands
{
	class Registry;
	class Replies;
}

namespace solar::modules
{
	class ModuleFunctions;
}

namespace solar::player
{
	struct LocalPlayer;
}

namespace solar::world
{
	struct WorldState;

	// One build of a module that makes terrain, shared by every copy of it. Each thing that goes wrong is only reported once,
	// whichever copy it happens in first
	struct GeneratorBuild
	{
		std::string name;

		// Set when any copy traps, and stops them all
		std::atomic<bool> hasStopped = false;

		// How much the copy that has the most has, in bytes
		std::atomic<uint64_t> memory = 0;

		std::atomic<bool> hasSetBadBlocks = false;
		std::atomic<bool> hasSetOtherChunk = false;
	};

	// One call into a copy of it, which is all that it can change
	struct GeneratorCall
	{
		GeneratorBuild& build;

		// The chunk it was asked for, and where that goes. Nothing while it is starting
		std::optional<ChunkCoord> wanted;
		std::span<BlockEntry> blocks;
	};

	// What the functions in the module API act on. Game code never says which world it means or which
	// module it is, so whoever calls into it says so here first. That is also why a module cannot act on
	// another side's world or claim to be another module
	struct CallContext
	{
		WorldState* world = nullptr;
		player::LocalPlayer* player = nullptr;
		OwnerId owner = engineOwner;

		// Only for a module that makes terrain. It runs on threads of its own while the game goes on, so it can only read what
		// never changes, which is the seed and the kinds of block
		GeneratorCall* generator = nullptr;

		// Where the commands it adds go, and who they are from
		commands::Registry* commands = nullptr;
		std::string_view package;

		// For calling back into the module that is running, if one is
		modules::ModuleFunctions* functions = nullptr;

		// Only while it is running a command
		commands::Replies* replies = nullptr;
	};

	// Whatever this thread runs while one of these exists acts on in_context
	class CallScope
	{
	public:
		explicit CallScope(const CallContext& in_context);
		~CallScope();

		CallScope(const CallScope&) = delete;
		CallScope& operator=(const CallScope&) = delete;

	private:
		CallContext previous;
	};

	// Asserts that there is one
	const CallContext& GetCallContext();
}
