#pragma once

// Commands are typed into the console and run by the server, or by the player's own game for a few that are only about
// that. The engine, the client and modules all add them here, so they all look and behave the same:
//
//   void Teleport(commands::Caller caller, commands::Position place);
//
//   commands::Add("teleport", Teleport, { .help = "Moves you somewhere at once", .parameters = "place" });
//
// What the function takes is what has to be typed after the name. That can be bool, any whole number, float, double,
// std::string_view, std::string or Position, and a std::optional of any of them may be left out if nothing but those
// comes after it. Starting with a Caller is a choice. By the time it is called everything typed has been checked, and
// whoever typed it is allowed to

#include "solar/core/DVec3.hpp"
#include "solar/modules/ModuleFunction.hpp"
#include "solar/text/Format.hpp"
#include "solar/world/World.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace solar::commands
{
	// How many things one command can take
	inline constexpr size_t mostParameters = 10;

	// Each can do everything those before it can
	enum class Access : uint8_t
	{
		// Any player
		EVERYONE,

		// Whoever the host trusts
		ADMIN,

		// Whoever runs the server, from their own game or from its terminal. Nobody can be given this, so nobody who joins over
		// a network ever has it
		OWNER,

		COUNT_
	};

	// Who typed it
	struct Caller
	{
		// Their character. None if it was typed into the server's terminal
		world::Entity character;

		Access access = Access::EVERYONE;
	};

	// Somewhere in the world, typed as three numbers. Each can start with ~ for how far from the caller instead
	struct Position
	{
		double x = 0.0;
		double y = 0.0;
		double z = 0.0;

		constexpr operator DVec3() const { return { x, y, z }; }
	};

	struct Description
	{
		// What it does, in a sentence
		std::string_view help = {};

		// What to call the parameters in the help, in order with a comma between them, as C++ does not say
		std::string_view parameters = {};

		Access access = Access::ADMIN;

		// Only from the server's own terminal, for what makes no sense from inside a game
		bool isTerminalOnly = false;
	};

	enum class ReplyKind : uint8_t
	{
		ANSWER,

		// It was not done, and this is why
		REFUSAL,

		COUNT_
	};

	namespace detail
	{
		enum class Kind : uint8_t
		{
			SWITCH,
			INT8,
			INT16,
			INT32,
			INT64,
			UINT8,
			UINT16,
			UINT32,
			UINT64,
			FLOAT,
			DOUBLE,
			TEXT,
			POSITION,

			COUNT_
		};

		struct Parameter
		{
			Kind kind = Kind::TEXT;
			bool isOptional = false;
		};

		// Gets the values one after another. One that is optional starts with a byte of 1 if it is there or 0 if it is not,
		// and text with how long it is in 4
		using Handler = std::function<void(const Caller&, std::span<const uint8_t>)>;

		void Register(std::string_view in_name, const Description& in_description, std::span<const Parameter> in_parameters, Handler in_handler);
		// What Register comes down to in a module, where the handler stays. The kinds are those of the parameters, and the first
		// in_requiredCount have to be there
		void RegisterFunction(
			std::string_view in_name,
			const Description& in_description,
			std::span<const uint8_t> in_kinds,
			uint32_t in_requiredCount,
			modules::ModuleFunction in_function
		);

		void SendReply(ReplyKind in_kind, std::string_view in_text);

		template <typename T>
		inline constexpr bool isOptional = false;

		template <typename T>
		inline constexpr bool isOptional<std::optional<T>> = true;

		template <typename T>
		consteval Kind KindOf()
		{
			if constexpr (std::is_same_v<T, bool>)
			{
				return Kind::SWITCH;
			}
			else if constexpr (std::is_integral_v<T> && !std::is_same_v<T, char>)
			{
				constexpr Kind signedKinds[] = { Kind::INT8, Kind::INT16, Kind::INT32, Kind::INT64 };
				constexpr Kind unsignedKinds[] = { Kind::UINT8, Kind::UINT16, Kind::UINT32, Kind::UINT64 };
				constexpr size_t size = sizeof(T) == 1 ? 0 : (sizeof(T) == 2 ? 1 : (sizeof(T) == 4 ? 2 : 3));

				return std::is_signed_v<T> ? signedKinds[size] : unsignedKinds[size];
			}
			else if constexpr (std::is_same_v<T, float>)
			{
				return Kind::FLOAT;
			}
			else if constexpr (std::is_same_v<T, double>)
			{
				return Kind::DOUBLE;
			}
			else if constexpr (std::is_same_v<T, std::string_view> || std::is_same_v<T, std::string>)
			{
				return Kind::TEXT;
			}
			else
			{
				static_assert(std::is_same_v<T, Position>, "A command cannot take this type. See the top of Commands.hpp for those it can");
				return Kind::POSITION;
			}
		}

		template <typename T>
		consteval Parameter ParameterOf()
		{
			if constexpr (isOptional<T>)
			{
				return { .kind = KindOf<typename T::value_type>(), .isOptional = true };
			}
			else
			{
				return { .kind = KindOf<T>() };
			}
		}

		// Takes the value off the front. They come from Parse, which has checked them
		template <typename T>
		T Read(std::span<const uint8_t>& inout_values)
		{
			if constexpr (isOptional<T>)
			{
				return Read<bool>(inout_values) ? T(Read<typename T::value_type>(inout_values)) : T();
			}
			else if constexpr (KindOf<T>() == Kind::TEXT)
			{
				const size_t length = Read<uint32_t>(inout_values);
				const T text(reinterpret_cast<const char*>(inout_values.data()), length);
				inout_values = inout_values.subspan(length);
				return text;
			}
			else
			{
				T value;
				std::memcpy(&value, inout_values.data(), sizeof(T));
				inout_values = inout_values.subspan(sizeof(T));
				return value;
			}
		}

		template <typename... Args>
		consteval bool AreOptionalLast()
		{
			bool isAnyOptional = false;
			bool isValid = true;
			((isValid = isValid && (isOptional<Args> || isAnyOptional == false), isAnyOptional = isAnyOptional || isOptional<Args>), ...);
			return isValid;
		}

		template <bool takesCaller, typename... Args, typename Function>
		void AddAs(std::string_view in_name, Function in_function, const Description& in_description)
		{
			static_assert(sizeof...(Args) <= mostParameters, "A command cannot take this many things. See mostParameters in Commands.hpp");
			static_assert(AreOptionalLast<Args...>(), "Only the last parameters of a command can be optional");

			static constexpr std::array<Parameter, sizeof...(Args)> parameters = { ParameterOf<Args>()... };

			Register(in_name, in_description, parameters, [function = std::move(in_function)](const Caller& in_caller, std::span<const uint8_t> in_values) mutable
			{
				// In braces, as that is what has them read from left to right
				std::tuple<Args...> values{ Read<Args>(in_values)... };

				std::apply([&](Args&... in_arguments)
				{
					if constexpr (takesCaller)
					{
						function(in_caller, std::move(in_arguments)...);
					}
					else
					{
						function(std::move(in_arguments)...);
					}
				}, values);

				// Neither is used by a command that takes nothing
				(void)in_caller;
				(void)in_values;
			});
		}

		// Finds what the function takes
		template <typename... Args>
		struct Signature
		{
			template <typename Function>
			static void Add(std::string_view in_name, Function in_function, const Description& in_description)
			{
				AddAs<false, std::remove_cvref_t<Args>...>(in_name, std::move(in_function), in_description);
			}
		};

		template <typename First, typename... Args>
			requires std::is_same_v<std::remove_cvref_t<First>, Caller>
		struct Signature<First, Args...>
		{
			template <typename Function>
			static void Add(std::string_view in_name, Function in_function, const Description& in_description)
			{
				AddAs<true, std::remove_cvref_t<Args>...>(in_name, std::move(in_function), in_description);
			}
		};

		template <typename Result, typename... Args>
		Signature<Args...> SignatureOf(const std::function<Result(Args...)>&);
	}

	// The name is made of a to z, 0 to 9 and _, and is what is typed. If another mod has one of the same name, whoever types
	// it has to say which they mean, as in base:teleport
	template <typename Function>
	void Add(std::string_view in_name, Function in_function, const Description& in_description = {})
	{
		using Signature = decltype(detail::SignatureOf(std::function{ in_function }));
		Signature::Add(in_name, std::move(in_function), in_description);
	}

	// Tells whoever typed the command, and nobody else. Only while it is running
	template <typename... Args>
	void Reply(text::FormatString<std::type_identity_t<Args>...> in_format, const Args&... in_args)
	{
		detail::SendReply(ReplyKind::ANSWER, text::Format(in_format, in_args...));
	}

	// The same, to say that it was not done and why. Shown in red
	template <typename... Args>
	void Refuse(text::FormatString<std::type_identity_t<Args>...> in_format, const Args&... in_args)
	{
		detail::SendReply(ReplyKind::REFUSAL, text::Format(in_format, in_args...));
	}
}
