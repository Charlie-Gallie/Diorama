#pragma once

#include "commands/Parse.hpp"
#include "solar/commands/CommandInfo.hpp"
#include "solar/commands/Commands.hpp"
#include "solar/core/DVec3.hpp"
#include "world/CallContext.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace solar::commands
{
	struct Command
	{
		// base:teleport, and who added it
		std::string name;
		world::OwnerId owner = world::engineOwner;

		std::string help;
		std::vector<NamedParameter> parameters;
		Access access = Access::ADMIN;
		bool isTerminalOnly = false;

		detail::Handler handler;
	};

	// Who typed a command, and what the server knows about them rather than what they say
	struct Asker
	{
		Caller caller;
		bool isTerminal = false;

		// What ~ is measured from
		std::optional<DVec3> position;
	};

	// Where the answers of the command that is running go
	class Replies
	{
	public:
		using Sink = std::function<void(ReplyKind, std::string_view)>;

		explicit Replies(Sink in_sink) : sink(std::move(in_sink)) {}

		// Only the first so many of a command are passed on, so that one gone wrong cannot flood whoever typed it
		void Send(ReplyKind in_kind, std::string_view in_text);

	private:
		Sink sink;
		size_t count = 0;
		size_t bytes = 0;
		bool isFull = false;
	};

	// Every command one side knows, whoever added them. The server has one and the client has another for its own
	class Registry
	{
	public:
		// Tells whoever wrote it in the log if it makes no sense, and leaves it out
		void Add(std::string_view in_package, world::OwnerId in_owner, std::string_view in_name, const Description& in_description, std::span<const detail::Parameter> in_parameters, detail::Handler in_handler);

		// Takes out everything somebody added, for when a module goes or is replaced
		void RemoveAllOf(world::OwnerId in_owner);

		// Says so in the log if anything this owner added is also there from another. While a new build of a module starts the old
		// one's are still there, so this is for once it has gone
		void ReportShared(world::OwnerId in_owner) const;

		// Finds what was typed, checks that the asker may do it and that it makes sense, and runs it. Anything wrong is a
		// refusal to them. The function it runs acts on in_context
		void Run(std::string_view in_line, const Asker& in_asker, world::CallContext in_context, const Replies::Sink& in_sink);

		// What the asker may use, in order of name
		std::vector<CommandInfo> List(const Asker& in_asker) const;

		// Goes up whenever List may have changed
		uint64_t GetRevision() const { return revision; }

	private:
		// In the order they were added. Two with the same full name are from two modules of one package, or two builds of one
		// module, and the last counts. Shared, so that one that changes what there is can finish
		std::vector<std::shared_ptr<Command>> commands;
		uint64_t revision = 1;
	};

	// What help answers, about all of in_commands or only the one that is asked for
	void ReplyWithHelp(std::span<const CommandInfo> in_commands, const std::optional<std::string>& in_name);
}
