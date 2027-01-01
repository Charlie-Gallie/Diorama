#include "solar/commands/Commands.hpp"

#include "commands/Registry.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/CallContext.hpp"

#include <utility>

namespace solar::commands::detail
{
	void Register(std::string_view in_name, const Description& in_description, std::span<const Parameter> in_parameters, Handler in_handler)
	{
		const world::CallContext& context = world::GetCallContext();
		SOLAR_ASSERT(context.commands != nullptr, "A command was added where there are none");

		context.commands->Add(context.package, context.owner, in_name, in_description, in_parameters, std::move(in_handler));
	}

	void SendReply(ReplyKind in_kind, std::string_view in_text)
	{
		Replies* const replies = world::GetCallContext().replies;

		if (replies == nullptr)
		{
			SOLAR_LOG_WARN(COMMANDS, "Nobody is there for a reply outside of a command: {}", in_text);
			return;
		}

		replies->Send(in_kind, in_text);
	}
}
