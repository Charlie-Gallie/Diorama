#include "commands/Registry.hpp"

#include "solar/core/Log.hpp"
#include "solar/text/Format.hpp"

#include <algorithm>
#include <utility>

namespace solar::commands
{
	namespace
	{
		constexpr size_t mostNameBytes = 32;
		constexpr size_t mostHelpBytes = 300;

		// Of one owner
		constexpr size_t mostCommands = 500;

		// To one command
		constexpr size_t mostReplies = 50;
		constexpr size_t mostReplyBytes = 32 * 1024;

		bool IsName(std::string_view in_name)
		{
			return in_name.empty() == false && in_name.size() <= mostNameBytes && std::all_of(in_name.begin(), in_name.end(), [](char in_letter)
			{
				return (in_letter >= 'a' && in_letter <= 'z') || (in_letter >= '0' && in_letter <= '9') || in_letter == '_';
			});
		}

		std::string_view Describe(detail::Kind in_kind)
		{
			switch (in_kind)
			{
			case detail::Kind::SWITCH:
				return "on or off";

			case detail::Kind::FLOAT:
			case detail::Kind::DOUBLE:
				return "number";

			case detail::Kind::TEXT:
				return "text";

			case detail::Kind::POSITION:
				return "x y z";

			default:
				return "whole number";
			}
		}

		std::string_view Trim(std::string_view in_text)
		{
			const size_t start = in_text.find_first_not_of(' ');
			return start == std::string_view::npos ? std::string_view() : in_text.substr(start, in_text.find_last_not_of(' ') - start + 1);
		}

		std::vector<NamedParameter> NameParameters(std::span<const detail::Parameter> in_parameters, std::string_view in_names)
		{
			std::vector<NamedParameter> named;

			for (const detail::Parameter& parameter : in_parameters)
			{
				const size_t comma = std::min(in_names.find(','), in_names.size());
				const std::string_view given = Trim(in_names.substr(0, comma));
				in_names.remove_prefix(std::min(comma + 1, in_names.size()));

				const std::string_view name = given.empty() ? Describe(parameter.kind) : given;
				named.push_back({ .parameter = parameter, .name = parameter.isOptional ? text::Format("[{}]", name) : text::Format("<{}>", name) });
			}

			return named;
		}

		std::string UsageOf(const Command& in_command)
		{
			std::string usage;

			for (const NamedParameter& parameter : in_command.parameters)
			{
				usage += usage.empty() ? "" : " ";
				usage += parameter.name;
			}

			return usage;
		}

		// As it is typed, with what follows it
		std::string ShowUse(std::string_view in_name, std::string_view in_usage)
		{
			return in_usage.empty() ? std::string(in_name) : text::Format("{} {}", in_name, in_usage);
		}

		bool IsAllowed(const Command& in_command, const Asker& in_asker)
		{
			return in_asker.caller.access >= in_command.access && (in_asker.isTerminal || in_command.isTerminalOnly == false);
		}
	}

	void Replies::Send(ReplyKind in_kind, std::string_view in_text)
	{
		if (isFull)
		{
			return;
		}

		if (count + 1 > mostReplies || bytes + in_text.size() > mostReplyBytes)
		{
			isFull = true;
			sink(ReplyKind::REFUSAL, "It had more to say, which has been left out");
			return;
		}

		++count;
		bytes += in_text.size();
		sink(in_kind, in_text);
	}

	void Registry::Add(std::string_view in_package, world::OwnerId in_owner, std::string_view in_name, const Description& in_description, std::span<const detail::Parameter> in_parameters, detail::Handler in_handler)
	{
		const std::string name = text::Format("{}:{}", in_package, in_name);

		if (IsName(in_name) == false)
		{
			SOLAR_LOG_ERR(COMMANDS, "{} cannot add a command called \"{}\". Names are up to {} of a to z, 0 to 9 and _", in_package, in_name.substr(0, mostNameBytes), mostNameBytes);
			return;
		}

		if (in_parameters.size() > mostParameters || in_description.help.size() > mostHelpBytes || in_description.parameters.size() > mostHelpBytes)
		{
			SOLAR_LOG_ERR(COMMANDS, "{} takes too much or has too long a description, so it was left out", name);
			return;
		}

		if (std::any_of(commands.begin(), commands.end(), [&](const auto& in_command) { return in_command->owner == in_owner && in_command->name == name; }))
		{
			SOLAR_LOG_ERR(COMMANDS, "{} was added twice, so only the first counts", name);
			return;
		}

		if (std::count_if(commands.begin(), commands.end(), [&](const auto& in_command) { return in_command->owner == in_owner; }) >= static_cast<std::ptrdiff_t>(mostCommands))
		{
			SOLAR_LOG_ERR(COMMANDS, "{} was left out, as there are {} commands from there already", name, mostCommands);
			return;
		}

		if ((in_description.help.empty() || IsPlainLine(in_description.help)) == false || (in_description.parameters.empty() || IsPlainLine(in_description.parameters)) == false)
		{
			SOLAR_LOG_ERR(COMMANDS, "{} has something in its description that cannot be shown, so it was left out", name);
			return;
		}

		commands.push_back(std::make_shared<Command>(Command{
			.name = name,
			.owner = in_owner,
			.help = std::string(in_description.help),
			.parameters = NameParameters(in_parameters, in_description.parameters),
			.access = in_description.access,
			.isTerminalOnly = in_description.isTerminalOnly,
			.handler = std::move(in_handler),
		}));

		++revision;
	}

	void Registry::RemoveAllOf(world::OwnerId in_owner)
	{
		if (std::erase_if(commands, [&](const auto& in_command) { return in_command->owner == in_owner; }) > 0)
		{
			++revision;
		}
	}

	void Registry::ReportShared(world::OwnerId in_owner) const
	{
		for (const std::shared_ptr<Command>& command : commands)
		{
			const bool isShared = std::any_of(commands.begin(), commands.end(), [&](const auto& in_other)
			{
				return in_other->owner != in_owner && in_other->name == command->name;
			});

			if (command->owner == in_owner && isShared)
			{
				SOLAR_LOG_WARN(COMMANDS, "Two modules both add {}, so only the last one to start counts", command->name);
			}
		}
	}

	void Registry::Run(std::string_view in_line, const Asker& in_asker, world::CallContext in_context, const Replies::Sink& in_sink)
	{
		Replies replies(in_sink);

		const auto refuse = [&](std::string_view in_text) { replies.Send(ReplyKind::REFUSAL, in_text); };

		if (IsPlainLine(in_line) == false)
		{
			refuse("That is too long, or has something in it that cannot be typed");
			return;
		}

		const std::string_view typed = TakeName(in_line);

		if (typed.empty())
		{
			return;
		}

		std::shared_ptr<Command> found;
		std::string others;

		for (const std::shared_ptr<Command>& command : commands)
		{
			if (IsNamed(command->name, typed))
			{
				// The same full name again only means that a later one counts instead
				if (found == nullptr || found->name != command->name)
				{
					others += found != nullptr ? " or " : "";
					others += command->name;
				}

				found = command;
			}
		}

		if (found == nullptr)
		{
			refuse(text::Format("There is no command called {}. Type help to see them all", typed));
			return;
		}

		if (others != found->name)
		{
			refuse(text::Format("Which do you mean, {}?", others));
			return;
		}

		if (IsAllowed(*found, in_asker) == false)
		{
			// Not worth a warning about the host in their own game
			if (in_asker.caller.access < found->access)
			{
				SOLAR_LOG_WARN(COMMANDS, "Somebody without the access for it tried to use {}", found->name);
			}

			if (found->isTerminalOnly)
			{
				refuse(text::Format("{} only works in the server's own terminal", typed));
			}
			else
			{
				refuse(text::Format("{} is only for {}", typed, std::string_view(found->access == Access::OWNER ? "the owner of the server" : "admins")));
			}

			return;
		}

		std::vector<uint8_t> values;
		std::string problem;

		if (Parse(in_line, found->parameters, in_asker.position, values, problem) == false)
		{
			refuse(text::Format("{}: {}. Use: {}", typed, problem, ShowUse(typed, UsageOf(*found))));
			return;
		}

		in_context.commands = this;
		in_context.owner = found->owner;
		in_context.package = std::string_view(found->name).substr(0, found->name.find(':'));
		in_context.replies = &replies;

		const world::CallScope scope(in_context);
		found->handler(in_asker.caller, values);
	}

	std::vector<CommandInfo> Registry::List(const Asker& in_asker) const
	{
		std::vector<CommandInfo> list;

		for (const std::shared_ptr<Command>& command : commands)
		{
			if (IsAllowed(*command, in_asker))
			{
				list.push_back({ .name = command->name, .usage = UsageOf(*command), .help = command->help });
			}
		}

		// Of those with the same full name only the last is left, as that is the one that runs
		std::reverse(list.begin(), list.end());
		std::stable_sort(list.begin(), list.end(), [](const CommandInfo& in_left, const CommandInfo& in_right) { return in_left.name < in_right.name; });
		list.erase(std::unique(list.begin(), list.end(), [](const CommandInfo& in_left, const CommandInfo& in_right) { return in_left.name == in_right.name; }), list.end());

		return list;
	}

	void ReplyWithHelp(std::span<const CommandInfo> in_commands, const std::optional<std::string>& in_name)
	{
		std::string answer;

		for (const CommandInfo& command : in_commands)
		{
			if (in_name.has_value() && IsNamed(command.name, *in_name) == false)
			{
				continue;
			}

			// The short name if that is enough
			const std::string_view shortName = GetShortName(command.name);
			const bool isShared = std::count_if(in_commands.begin(), in_commands.end(), [&](const CommandInfo& in_other) { return GetShortName(in_other.name) == shortName; }) > 1;

			answer += answer.empty() ? "" : "\n";
			answer += ShowUse(isShared || in_name.has_value() ? std::string_view(command.name) : shortName, command.usage);
			answer += command.help.empty() ? "" : " - ";
			answer += command.help;
		}

		if (answer.empty())
		{
			Refuse("There is no command called {}", in_name.value_or(""));
			return;
		}

		Reply("{}", answer);
	}
}
