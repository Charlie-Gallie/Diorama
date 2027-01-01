#include "solar/commands/Commands.hpp"

#include "Functions.hpp"

#include <utility>
#include <vector>

// A module's own half of commands::Add, compiled into every module. The handler stays here, and the engine is told what the
// command takes and which function to call
namespace solar::commands::detail
{
	void Register(std::string_view in_name, const Description& in_description, std::span<const Parameter> in_parameters, Handler in_handler)
	{
		std::vector<uint8_t> kinds;
		uint32_t requiredCount = 0;

		for (const Parameter& parameter : in_parameters)
		{
			kinds.push_back(static_cast<uint8_t>(parameter.kind));
			requiredCount += parameter.isOptional ? 0 : 1;
		}

		// The caller comes before the values, as RegisterFunction in the engine writes it
		const modules::ModuleFunction function = modules::KeepFunction([handler = std::move(in_handler)](std::span<const uint8_t> in_values)
		{
			Caller caller;
			caller.character.value = Read<uint64_t>(in_values);
			caller.access = static_cast<Access>(Read<uint8_t>(in_values));

			handler(caller, in_values);
		});

		RegisterFunction(in_name, in_description, kinds, requiredCount, function);
	}
}
