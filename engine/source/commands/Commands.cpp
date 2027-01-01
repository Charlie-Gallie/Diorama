#include "solar/commands/Commands.hpp"

#include "commands/Registry.hpp"
#include "modules/ModuleFunctions.hpp"
#include "solar/core/Assert.hpp"
#include "solar/core/Log.hpp"
#include "world/CallContext.hpp"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace solar::commands::detail
{
	void Register(std::string_view in_name, const Description& in_description, std::span<const Parameter> in_parameters, Handler in_handler)
	{
		const world::CallContext& context = world::GetCallContext();
		SOLAR_ASSERT(context.commands != nullptr, "A command was added where there are none, as in a module that makes terrain");

		context.commands->Add(context.package, context.owner, in_name, in_description, in_parameters, std::move(in_handler));
	}

	void RegisterFunction(
		std::string_view in_name,
		const Description& in_description,
		std::span<const uint8_t> in_kinds,
		uint32_t in_requiredCount,
		modules::ModuleFunction in_function
	)
	{
		// Only a module built some other way than with the SDK could send such a thing
		if (in_kinds.size() > mostParameters || std::any_of(in_kinds.begin(), in_kinds.end(), [](uint8_t in_kind) { return in_kind >= static_cast<uint8_t>(Kind::COUNT_); }))
		{
			SOLAR_LOG_ERR(COMMANDS, "{} added a command that takes too much, or something that does not exist, so it was left out", world::GetCallContext().package);
			return;
		}

		std::vector<Parameter> parameters;

		for (const uint8_t kind : in_kinds)
		{
			parameters.push_back({ .kind = static_cast<Kind>(kind), .isOptional = parameters.size() >= in_requiredCount });
		}

		// Stays where it is for as long as its commands are there
		modules::ModuleFunctions* const functions = world::GetCallContext().functions;
		SOLAR_ASSERT(functions != nullptr, "Only a module can give the engine one of its functions");

		Register(in_name, in_description, parameters, [functions, in_function](const Caller& in_caller, std::span<const uint8_t> in_values)
		{
			if (functions->HasStopped())
			{
				SendReply(ReplyKind::REFUSAL, "The mod it is from has stopped, so it does nothing. The log says why");
				return;
			}

			// Who it is, then the values, as Register in sdk/source/Commands.cpp reads them
			std::vector<uint8_t> bytes(sizeof(uint64_t) + sizeof(uint8_t) + in_values.size());
			std::memcpy(bytes.data(), &in_caller.character.value, sizeof(uint64_t));
			bytes[sizeof(uint64_t)] = static_cast<uint8_t>(in_caller.access);
			std::copy(in_values.begin(), in_values.end(), bytes.begin() + sizeof(uint64_t) + sizeof(uint8_t));

			if (functions->Call(in_function, bytes) == false)
			{
				SendReply(ReplyKind::REFUSAL, "It went wrong, and the mod it is from has been stopped. The log says why");
			}
		});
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
