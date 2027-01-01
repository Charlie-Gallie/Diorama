#include "commands/Call.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <boost/pfr.hpp>

#include "commands/Parse.hpp"
#include "modules/ModuleApiHeaders.hpp"
#include "player/LocalPlayer.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/text/Format.hpp"
#include "world/CallContext.hpp"
#include "world/WorldState.hpp"

// The table of functions is generated from the list of what modules can call and from the types of
// those functions, so a function added to the list can be called from the console as well.
//
// Values are typed in the order the function takes them.
// A struct is typed as its fields in order, and fields left out at the end keep their defaults.
// In braces a struct can be anywhere, and its fields can be named:
//
//   call world::SetTransform this 1 2 3
//   call world::SetTransform this {scale=2 position={~ ~1 ~}}
namespace solar::commands
{
	namespace
	{
	// Every name in the list starts with this, so it is never shown.
	constexpr std::string_view ENGINE_PREFIX = "solar::";

	constexpr std::string_view SCOPE_SEPARATOR = "::";

	template <typename T>
	concept Number = std::is_arithmetic_v<T> && !std::is_same_v<T, bool> && !std::is_same_v<T, char>;

	template <typename T>
	concept Enum = std::is_enum_v<T> && requires { T::COUNT_; };

	template <typename T>
	concept Struct = std::is_class_v<T> && std::is_aggregate_v<T>;

	template <typename T, size_t Index>
	using Field = std::remove_cv_t<boost::pfr::tuple_element_t<Index, T>>;

	template <Struct T>
	using Fields = std::make_index_sequence<boost::pfr::tuple_size_v<T>>;

	// A struct that only gives another type a distinct name, such as BlockType.
	// It is typed as the value inside it.
	template <typename T>
	concept Wrapper = Struct<T> && boost::pfr::tuple_size_v<T> == 1;

	// Whether a value can be typed and shown, which a list cannot.
	template <typename T>
	consteval bool IsTypable()
	{
		if constexpr (Struct<T>)
		{
			return []<size_t... Index>(std::index_sequence<Index...>)
			{
				return (IsTypable<Field<T, Index>>() && ...);
			}(Fields<T>{});
		}
		else
		{
			return Number<T> || Enum<T> || std::is_same_v<T, bool> || std::is_same_v<T, std::string_view>;
		}
	}

	// Whether every field has a single letter name, as in a position.
	// Part of a vector has no meaning, and the order of its fields is well known.
	template <Struct T>
	consteval bool IsVector()
	{
		for (const std::string_view name : boost::pfr::names_as_array<T>())
		{
			if (name.size() != 1)
			{
				return false;
			}
		}

		return true;
	}

	template <typename T>
	std::string Describe()
	{
		if constexpr (std::is_same_v<T, world::Entity>)
		{
			return "entity";
		}
		else if constexpr (std::is_same_v<T, bool>)
		{
			return "on or off";
		}
		else if constexpr (std::is_same_v<T, std::string_view>)
		{
			return "text";
		}
		else if constexpr (Enum<T>)
		{
			return text::Format("0 to {}", static_cast<int64_t>(T::COUNT_) - 1);
		}
		else if constexpr (Number<T>)
		{
			return std::is_integral_v<T> ? "whole number" : "number";
		}
		else if constexpr (Wrapper<T>)
		{
			return Describe<Field<T, 0>>();
		}
		else
		{
			static constexpr auto names = boost::pfr::names_as_array<T>();

			return []<size_t... Index>(std::index_sequence<Index...>)
			{
				std::string fields;

				const auto addField = [&fields]<typename F>(std::string_view in_name, std::type_identity<F>)
				{
					fields += fields.empty() ? "" : " ";
					fields += in_name;

					if constexpr (Struct<F> && !Wrapper<F>)
					{
						fields += "=" + Describe<F>();
					}
				};

				(addField(names[Index], std::type_identity<Field<T, Index>>{}), ...);
				return "{" + fields + "}";
			}(Fields<T>{});
		}
	}

	template <typename T>
	std::string DescribeParameter()
	{
		const std::string description = Describe<T>();
		return description.starts_with('{') ? description : text::Format("<{}>", description);
	}

	// Uses the syntax that Reader accepts, so a result can be typed back.
	template <typename T>
	std::string Show(const T& in_value)
	{
		if constexpr (std::is_same_v<T, std::string_view>)
		{
			return text::Format("\"{}\"", in_value);
		}
		else if constexpr (Enum<T>)
		{
			return text::Format("{}", static_cast<int64_t>(in_value));
		}
		else if constexpr (Wrapper<T>)
		{
			return Show(boost::pfr::get<0>(in_value));
		}
		else if constexpr (Struct<T>)
		{
			static constexpr auto names = boost::pfr::names_as_array<T>();
			std::string shown;

			boost::pfr::for_each_field(in_value, [&shown](const auto& in_field, [[maybe_unused]] size_t in_index)
			{
				shown += shown.empty() ? "" : " ";

				if constexpr (IsVector<T>() == false)
				{
					shown += names[in_index];
					shown += "=";
				}

				shown += Show(in_field);
			});

			return "{" + shown + "}";
		}
		else
		{
			return text::Format("{}", in_value);
		}
	}

	// What the words me, this and last currently stand for.
	struct Meanings
	{
		world::Entity me;
		world::Entity pointedAt;

		// The entity returned by the most recent call that returned one.
		world::Entity last;

		std::optional<DVec3> myPosition;
		std::optional<DVec3> pointedPosition;
	};

	// Takes values off the front of the typed text.
	// Each Try function returns false if the text does not fit, with the reason in GetProblem.
	class Reader
	{
	public:
		Reader(std::string_view in_text, const Meanings& in_meanings) :
			text(in_text.substr(0, in_text.find_last_not_of(' ') + 1)),
			meanings(in_meanings)
		{
			SkipSpaces(text);
		}

		template <typename T>
		[[nodiscard]] bool TryReadParameter([[maybe_unused]] bool in_isLast, T& inout_value)
		{
			if (text.empty())
			{
				return Refuse(text::Format("it needs {}", DescribeParameter<T>()));
			}

			// Text at the end needs no quotes, as in any command.
			if constexpr (std::is_same_v<T, std::string_view>)
			{
				const std::string_view rest = text;

				if (TryRead(inout_value) == false)
				{
					return false;
				}

				if (in_isLast && text.empty() == false)
				{
					inout_value = rest;
					text = {};
				}

				return true;
			}
			else
			{
				return TryRead(inout_value);
			}
		}

		[[nodiscard]] bool TryFinish()
		{
			return text.empty() || Refuse(text::Format("there is no use for {}", Quote(text)));
		}

		const std::string& GetProblem() const
		{
			return problem;
		}

		// Every entity that has been read.
		const std::vector<world::Entity>& GetEntities() const
		{
			return entities;
		}

	private:
		// Always returns false, so that a failure can be returned in one statement.
		bool Refuse(std::string in_problem)
		{
			problem = std::move(in_problem);
			return false;
		}

		// Whether there is more before the end or a closing brace.
		bool HasValue() const
		{
			return text.empty() == false && (depth == 0 || text.starts_with('}') == false);
		}

		[[nodiscard]] bool TryTakeNext(std::string& out_word)
		{
			if (text.starts_with('"'))
			{
				return TryTakeWord(text, out_word) || Refuse("the quotes never end");
			}

			// Braces only end a word inside other braces.
			out_word = text.substr(0, text.find_first_of(depth > 0 ? " {}" : " "));
			text.remove_prefix(out_word.size());
			SkipSpaces(text);
			return true;
		}

		template <typename T>
		[[nodiscard]] bool TryRead(T& inout_value)
		{
			if constexpr (Struct<T> && !Wrapper<T>)
			{
				return text.starts_with('{') ? TryReadBraces(inout_value) : TryReadFields(inout_value);
			}
			else
			{
				std::string word;
				return TryTakeNext(word) && TryReadWord(word, inout_value);
			}
		}

		template <typename T>
		[[nodiscard]] bool TryReadWord(const std::string& in_word, T& out_value)
		{
			if constexpr (std::is_same_v<T, world::Entity>)
			{
				return TryReadEntity(in_word, out_value);
			}
			else if constexpr (std::is_same_v<T, std::string_view>)
			{
				out_value = kept.emplace_back(in_word);
				return true;
			}
			else if constexpr (std::is_same_v<T, bool>)
			{
				return TryParseSwitch(in_word, out_value, problem);
			}
			else if constexpr (Enum<T>)
			{
				int64_t value = 0;

				if (TryParseNumber(in_word, value, problem) == false)
				{
					return false;
				}

				if (value < 0 || value >= static_cast<int64_t>(T::COUNT_))
				{
					return Refuse(text::Format("{} is not {}", Quote(in_word), Describe<T>()));
				}

				out_value = static_cast<T>(value);
				return true;
			}
			else if constexpr (Number<T>)
			{
				return TryParseNumber(in_word, out_value, problem);
			}
			else
			{
				return TryReadWord(in_word, boost::pfr::get<0>(out_value));
			}
		}

		[[nodiscard]] bool TryReadEntity(const std::string& in_word, world::Entity& out_entity)
		{
			std::string_view problemIfNone;

			if (in_word == "me")
			{
				out_entity = meanings.me;
				problemIfNone = "you have no character";
			}
			else if (in_word == "this")
			{
				out_entity = meanings.pointedAt;
				problemIfNone = "there is no entity under your cursor";
			}
			else if (in_word == "last")
			{
				out_entity = meanings.last;
				problemIfNone = "no call has given an entity yet";
			}
			else if (TryParseNumber(in_word, out_entity.value, problem) == false)
			{
				return Refuse(text::Format(
					"{} is not an entity. Use its number, me, this for the one under the cursor or last for the "
					"last one a call gave",
					Quote(in_word)
				));
			}

			// A number that is no entity is passed on, as a module could do the same.
			if (out_entity.IsValid() == false && problemIfNone.empty() == false)
			{
				return Refuse(std::string(problemIfNone));
			}

			entities.push_back(out_entity);
			return true;
		}

		// Reads a struct without braces, as its fields in order until no text is left.
		template <Struct T>
		[[nodiscard]] bool TryReadFields(T& inout_value)
		{
			bool isValid = true;

			if constexpr (std::is_same_v<T, DVec3>)
			{
				if (const std::optional<bool> isRead = TryReadNamedPosition(inout_value); isRead.has_value())
				{
					return *isRead;
				}
			}

			boost::pfr::for_each_field(inout_value, [this, &isValid](auto& inout_field, size_t in_index)
			{
				if (isValid && HasValue())
				{
					isValid = TryReadField<T>(in_index, inout_field);
				}
				else if (isValid && IsVector<T>())
				{
					isValid = Refuse(text::Format("{} has to be whole", Describe<T>()));
				}
			});

			return isValid;
		}

		template <Struct T>
		[[nodiscard]] bool TryReadBraces(T& inout_value)
		{
			static constexpr size_t fieldCount = boost::pfr::tuple_size_v<T>;
			size_t next = 0;
			bool isNamed = false;

			++depth;
			text.remove_prefix(1);
			SkipSpaces(text);

			while (HasValue())
			{
				bool isValid = true;

				if (TryReadFieldName<T>(next, isNamed) == false)
				{
					return false;
				}

				if (next >= fieldCount)
				{
					return Refuse(text::Format("there is too much for {}", Describe<T>()));
				}

				boost::pfr::for_each_field(inout_value, [this, next, &isValid](auto& inout_field, size_t in_index)
				{
					if (in_index == next)
					{
						isValid = TryReadField<T>(in_index, inout_field);
					}
				});

				if (isValid == false)
				{
					return false;
				}

				++next;
			}

			if (text.empty())
			{
				return Refuse("a { is never closed");
			}

			if constexpr (IsVector<T>())
			{
				if (isNamed == false && next > 0 && next < fieldCount)
				{
					return Refuse(text::Format("{} has to be whole", Describe<T>()));
				}
			}

			--depth;
			text.remove_prefix(1);
			SkipSpaces(text);
			return true;
		}

		// Moves on to the named field if the text continues with a name and =.
		// Changes nothing otherwise.
		template <Struct T>
		[[nodiscard]] bool TryReadFieldName(size_t& inout_next, bool& inout_isNamed)
		{
			static constexpr auto names = boost::pfr::names_as_array<T>();
			const std::string_view name = text.substr(0, text.find_first_of("= {}\""));
			std::string_view afterName = text.substr(name.size());

			SkipSpaces(afterName);

			if (afterName.starts_with('=') == false)
			{
				return true;
			}

			inout_next = static_cast<size_t>(std::find(names.begin(), names.end(), name) - names.begin());
			inout_isNamed = true;

			if (inout_next == names.size())
			{
				return Refuse(text::Format("nothing in {} is called {}", Describe<T>(), Quote(name)));
			}

			text = afterName.substr(1);
			SkipSpaces(text);

			return HasValue() || Refuse(text::Format("{} is given nothing", names[inout_next]));
		}

		// T is the struct that the field belongs to.
		template <Struct T, typename F>
		[[nodiscard]] bool TryReadField([[maybe_unused]] size_t in_index, F& inout_field)
		{
			if constexpr (std::is_same_v<T, DVec3>)
			{
				std::optional<double> origin;
				std::string word;

				if (meanings.myPosition.has_value())
				{
					const DVec3& position = *meanings.myPosition;
					origin = std::array{ position.x, position.y, position.z }[in_index];
				}

				return TryTakeNext(word) && TryParseCoordinate(word, origin, inout_field, problem);
			}
			else
			{
				return TryRead(inout_field);
			}
		}

		// Reads me or this as a place.
		// Returns nothing, and takes no text, if the next word is neither.
		std::optional<bool> TryReadNamedPosition(DVec3& inout_position)
		{
			const std::string_view before = text;
			std::string word;

			if (TryTakeNext(word) && (word == "me" || word == "this"))
			{
				const bool isMe = word == "me";
				const std::optional<DVec3>& position = isMe ? meanings.myPosition : meanings.pointedPosition;

				if (position.has_value() == false)
				{
					return Refuse(isMe ? "you have no character" : "your cursor is not over the ground");
				}

				inout_position = *position;
				return true;
			}

			text = before;
			problem.clear();
			return std::nullopt;
		}

		std::string_view text;
		const Meanings& meanings;
		std::string problem;

		// How many braces are open.
		int depth = 0;

		std::vector<world::Entity> entities;

		// Owns the text that differs from what was typed, such as text with its quotes removed.
		// Values refer to it, and a deque never moves its elements as it grows.
		std::deque<std::string> kept;
	};

	struct Callable
	{
		// Without ENGINE_PREFIX.
		std::string_view name;

		// Both are null if the function takes or returns something that cannot be typed.
		std::string (*describe)() = nullptr;
		bool (*tryCall)(Reader& inout_reader, std::string& out_answer, world::Entity& out_entity) = nullptr;
	};

	// Most functions ignore an entity that does not exist, which should not look like success.
	std::string DescribeOutcome(const std::vector<world::Entity>& in_entities)
	{
		const world::EntityStore& store = world::GetCallContext().world->entities;

		const auto missing = std::find_if(in_entities.begin(), in_entities.end(), [&store](world::Entity in_entity)
		{
			return store.IsAlive(in_entity) == false;
		});

		if (missing == in_entities.end())
		{
			return "Done";
		}

		return text::Format("Called, but there is no entity {}", missing->value);
	}

	// Returns false without calling the function if the typed text does not fit.
	template <auto Function, typename Result, typename... Args>
	bool TryCall(Reader& inout_reader, std::string& out_answer, world::Entity& out_entity)
	{
		std::tuple<std::remove_cvref_t<Args>...> values;

		const bool isRead = [&]<size_t... Index>(std::index_sequence<Index...>)
		{
			return (inout_reader.TryReadParameter(Index + 1 == sizeof...(Args), std::get<Index>(values)) && ...);
		}(std::index_sequence_for<Args...>{});

		out_entity = {};

		if (isRead == false || inout_reader.TryFinish() == false)
		{
			return false;
		}

		if constexpr (std::is_void_v<Result>)
		{
			// Described first, because the call itself may destroy an entity.
			out_answer = DescribeOutcome(inout_reader.GetEntities());
			std::apply(Function, values);
		}
		else
		{
			const Result result = std::apply(Function, values);
			out_answer = Show(result);

			if constexpr (std::is_same_v<Result, world::Entity>)
			{
				out_entity = result;
			}
		}

		return true;
	}

	template <typename... Args>
	std::string DescribeParameters()
	{
		std::string all;
		((all += (all.empty() ? "" : " ") + DescribeParameter<std::remove_cvref_t<Args>>()), ...);
		return all;
	}

	template <auto Function, typename Result, typename... Args>
	constexpr Callable MakeCallableAs(std::string_view in_name, Result (*)(Args...))
	{
		constexpr bool canTypeParameters = (IsTypable<std::remove_cvref_t<Args>>() && ...);
		Callable callable{ .name = in_name.substr(ENGINE_PREFIX.size()) };

		if constexpr (canTypeParameters && (std::is_void_v<Result> || IsTypable<Result>()))
		{
			callable.describe = &DescribeParameters<Args...>;
			callable.tryCall = &TryCall<Function, Result, Args...>;
		}

		return callable;
	}

	template <auto Function>
	constexpr Callable MakeCallable(std::string_view in_name)
	{
		return MakeCallableAs<Function>(in_name, Function);
	}

	// clang-format off
	constexpr Callable CALLABLES[] = {
#define SOLAR_API(in_function) MakeCallable<&in_function>(#in_function),
#define SOLAR_API_ANYWHERE(in_function) MakeCallable<&in_function>(#in_function),
#include "solar/modules/ModuleApi.inl"
#undef SOLAR_API_ANYWHERE
#undef SOLAR_API
	};
	// clang-format on

	// Whether only the SDK calls it, on behalf of a module.
	bool IsInternal(const Callable& in_callable)
	{
		return in_callable.name.find("detail::") != std::string_view::npos;
	}

	// Only changes A to Z, which is all that the name of a function contains.
	std::string ToLower(std::string_view in_text)
	{
		std::string lower(in_text);

		for (char& letter : lower)
		{
			if (letter >= 'A' && letter <= 'Z')
			{
				letter = static_cast<char>(letter - 'A' + 'a');
			}
		}

		return lower;
	}

	// Accepts the whole name or the end of it, as in SetModel.
	bool IsCalled(const Callable& in_callable, std::string_view in_lowerName)
	{
		const std::string name = ToLower(ENGINE_PREFIX) + ToLower(in_callable.name);
		return name == in_lowerName || name.ends_with(std::string(SCOPE_SEPARATOR) + std::string(in_lowerName));
	}

	std::string DescribeUse(const Callable& in_callable)
	{
		if (in_callable.tryCall == nullptr)
		{
			return text::Format("{} takes or gives a list, so it cannot be called from here", in_callable.name);
		}

		const std::string parameters = in_callable.describe();
		return text::Format("{}{}{}", in_callable.name, parameters.empty() ? "" : " ", parameters);
	}

	// Returns null unless exactly one function has the name.
	const Callable* FindCallable(std::string_view in_lowerName)
	{
		const Callable* found = nullptr;

		for (const Callable& callable : CALLABLES)
		{
			if (IsInternal(callable) || IsCalled(callable, in_lowerName) == false)
			{
				continue;
			}

			if (found != nullptr)
			{
				return nullptr;
			}

			found = &callable;
		}

		return found;
	}

	// Lists the functions with the text anywhere in their name, which is all of them if it is empty.
	void ReplyWithFunctions(std::string_view in_text)
	{
		const std::string lowerText = ToLower(in_text);
		std::string functions;

		for (const Callable& callable : CALLABLES)
		{
			if (IsInternal(callable) == false && ToLower(callable.name).find(lowerText) != std::string::npos)
			{
				functions += functions.empty() ? "" : "\n";
				functions += DescribeUse(callable);
			}
		}

		if (functions.empty())
		{
			Refuse("There is no function called {}. Type call by itself to see them all", Quote(in_text));
			return;
		}

		Reply("{}", functions);

		if (in_text.empty())
		{
			Reply(
				"For an entity, me is your character, this is the one under your cursor and last is the last one a "
				"call gave. me and this work as places too"
			);
			Reply(
				"What is in {{}} can have its end left out, or be named as in {{scale=2 position=this}}. Whatever is "
				"left out is as if it was new, not as it was"
			);
		}
	}

	Meanings FindMeanings(const Caller& in_caller, world::Entity in_last)
	{
		const world::CallContext& context = world::GetCallContext();
		const player::Input& input = context.player->input;
		Meanings meanings;

		meanings.last = in_last;

		// The terminal of the server has neither a character nor a cursor.
		if (context.world->entities.IsAlive(in_caller.character) == false)
		{
			return meanings;
		}

		meanings.me = in_caller.character;
		meanings.myPosition = context.world->entities.GetTransform(in_caller.character).position;
		meanings.pointedAt = input.cursorEntity;
		meanings.pointedPosition = input.cursorOnBlock ? std::optional(input.cursorPoint) : std::nullopt;
		return meanings;
	}

	void RunCall(
		const Caller& in_caller,
		std::string_view in_name,
		std::string_view in_values,
		world::Entity& inout_last
	)
	{
		const Callable* const callable = FindCallable(ToLower(in_name));
		const Meanings meanings = FindMeanings(in_caller, inout_last);
		Reader reader(in_values, meanings);
		std::string answer;
		world::Entity entity;

		if (callable == nullptr)
		{
			ReplyWithFunctions(in_name);
			return;
		}

		if (callable->tryCall == nullptr)
		{
			Refuse("{}", DescribeUse(*callable));
			return;
		}

		if (callable->tryCall(reader, answer, entity) == false)
		{
			Refuse("{}: {}. Use: {}", callable->name, reader.GetProblem(), DescribeUse(*callable));
			return;
		}

		inout_last = entity.IsValid() ? entity : inout_last;
		Reply("{}", answer);
	}
	}

	void AddCall()
	{
		const Description description = {
			.help = "Calls a function mods can use, or shows which there are",
			.parameters = "function, values",
			.access = Access::OWNER,
		};

		const auto runCall = [last = world::Entity{}](
			const Caller& in_caller,
			std::optional<std::string_view> in_function,
			std::optional<std::string_view> in_values
		) mutable
		{
			RunCall(in_caller, in_function.value_or(""), in_values.value_or(""), last);
		};

		Add("call", runCall, description);
	}
}
