#pragma once

// Turns an engine function into something a module can import, using nothing but the function's own
// type. A module calls the engine's real declaration, and its compiler turns each argument into Wasm
// numbers following the WebAssembly C calling convention. This reads those numbers back into the
// declared types, checks every one, and calls the function.
//
// How each argument travels, as clang compiles it for wasm32:
//   numbers, bool and enums             as themselves (i32, i64, f32 or f64)
//   a struct with a single field        as that field
//   any other struct, std::string_view  as the address of a copy in the module's memory
//   std::span<const T> of numbers       the same, a copy of where the values start and how many there are
//   const T&                            as the address of the T in the module's memory
//   a returned struct of several fields  through an address the module passes first, which the engine
//                                        writes the result to
//
// Text and spans arrive as views straight into the module's memory, which are only valid for the call,
// because the module's memory is thrown away when it reloads. An engine function that keeps what a
// module passed has to copy it.
//
// A float or double has to be finite. NaN and infinity are refused everywhere rather than checked per
// function, so no engine function ever has to wonder whether a module sent one.
//
// Shared structs use fixed-size types only. A module is 32-bit, so a field such as size_t or long is a
// different size on each side, and nothing here can tell.

#include "solar/text/Format.hpp"

#include <boost/pfr.hpp>
#include <wasmtime.hh>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace solar::modules
{
	// Defines one engine function in the linker under the name a module imports it by
	using DefineFunc = wasmtime::Result<std::monostate> (*)(
		wasmtime::Linker& in_linker,
		std::string_view in_module,
		std::string_view in_import,
		std::string_view in_name
	);

	struct Binding
	{
		// As written in the module API list, such as "solar::log::Write"
		std::string_view name;
		DefineFunc define;

		// Whether a module that makes terrain can call it, which it does from threads of its own
		bool isForGenerators = false;
	};

	namespace detail
	{
		using Memory = std::span<const uint8_t>;
		using WritableMemory = std::span<uint8_t>;

		template <typename T>
		inline constexpr bool alwaysFalse = false;

		template <typename T>
		concept Number = std::is_arithmetic_v<T>;

		template <typename T>
		concept Enum = std::is_enum_v<T>;

		template <typename T>
		concept Struct = std::is_class_v<T> && std::is_aggregate_v<T>;

		// A struct that only gives one whole number a type of its own, such as BlockEntry, which every
		// compiler lays out exactly as that number. Not bool, since each of those would need checking
		template <typename T>
		concept WrappedInteger = Struct<T> && boost::pfr::tuple_size_v<T> == 1 && std::is_integral_v<boost::pfr::tuple_element_t<0, T>> && !std::is_same_v<boost::pfr::tuple_element_t<0, T>, bool> && sizeof(T) == sizeof(boost::pfr::tuple_element_t<0, T>);

		// Added in 64 bits, where a range ending near the top of a 32-bit memory cannot wrap round
		inline bool IsInMemory(Memory in_memory, uint64_t in_address, uint64_t in_size)
		{
			return in_address + in_size <= in_memory.size();
		}

		// --- How a value is laid out in a module's memory ---

		template <typename T>
		struct Layout
		{
			static_assert(alwaysFalse<T>, "This type cannot cross the module boundary yet");
		};

		template <Number T>
		struct Layout<T>
		{
			// long double is 16 bytes in a module and usually 8 in the engine, and wchar_t differs on Windows
			static_assert(!std::is_same_v<T, long double>, "long double is a different size in a module");
			static_assert(!std::is_same_v<T, wchar_t>, "wchar_t is a different size in a module");

			static constexpr uint64_t size = sizeof(T);
			static constexpr uint64_t align = alignof(T);

			static bool Read(Memory in_memory, uint64_t in_address, T& out_value)
			{
				if (!IsInMemory(in_memory, in_address, size))
				{
					return false;
				}

				if constexpr (std::is_same_v<T, bool>)
				{
					const uint8_t byte = in_memory[in_address];

					if (byte > 1)
					{
						return false;
					}

					out_value = byte == 1;
				}
				else
				{
					std::memcpy(&out_value, in_memory.data() + in_address, size);

					if constexpr (std::is_floating_point_v<T>)
					{
						if (!std::isfinite(out_value))
						{
							return false;
						}
					}
				}

				return true;
			}

			static bool Write(WritableMemory in_memory, uint64_t in_address, const T& in_value)
			{
				if (!IsInMemory(in_memory, in_address, size))
				{
					return false;
				}

				if constexpr (std::is_same_v<T, bool>)
				{
					in_memory[in_address] = in_value ? 1 : 0;
				}
				else
				{
					std::memcpy(in_memory.data() + in_address, &in_value, size);
				}

				return true;
			}
		};

		// The engine relies on an enum holding one of its values, so a module's is checked. Enums that
		// cross list their values from zero with nothing skipped and COUNT_ last, as Category does
		template <Enum T>
		constexpr bool IsValidEnum(std::underlying_type_t<T> in_value)
		{
			static_assert(requires { T::COUNT_; }, "An enum crossing the module boundary needs COUNT_ after its last value");

			using Underlying = std::underlying_type_t<T>;
			const Underlying count = static_cast<Underlying>(T::COUNT_);

			if constexpr (std::is_signed_v<Underlying>)
			{
				return in_value >= 0 && in_value < count;
			}
			else
			{
				return in_value < count;
			}
		}

		template <Enum T>
		struct Layout<T>
		{
			using Underlying = std::underlying_type_t<T>;

			static constexpr uint64_t size = Layout<Underlying>::size;
			static constexpr uint64_t align = Layout<Underlying>::align;

			static bool Read(Memory in_memory, uint64_t in_address, T& out_value)
			{
				Underlying value{};

				if (!Layout<Underlying>::Read(in_memory, in_address, value) || !IsValidEnum<T>(value))
				{
					return false;
				}

				out_value = static_cast<T>(value);
				return true;
			}

			static bool Write(WritableMemory in_memory, uint64_t in_address, const T& in_value)
			{
				return Layout<Underlying>::Write(in_memory, in_address, static_cast<Underlying>(in_value));
			}
		};

		// libc++'s string_view, as a module has it: where the text starts, then its length
		template <>
		struct Layout<std::string_view>
		{
			static constexpr uint64_t size = 8;
			static constexpr uint64_t align = 4;

			static bool Read(Memory in_memory, uint64_t in_address, std::string_view& out_value)
			{
				uint32_t data = 0;
				uint32_t length = 0;

				if (!Layout<uint32_t>::Read(in_memory, in_address, data) ||
					!Layout<uint32_t>::Read(in_memory, in_address + 4, length) ||
					!IsInMemory(in_memory, data, length))
				{
					return false;
				}

				out_value = std::string_view(reinterpret_cast<const char*>(in_memory.data() + data), length);
				return true;
			}
		};

		// Read in place, which only works because a number is laid out the same in a module as in the
		// engine. A struct of several fields is not, so a span of those would have to be copied field by field
		template <typename T>
			requires Number<T> || WrappedInteger<T>
		struct Layout<std::span<const T>>
		{
			static_assert(!std::is_same_v<T, bool>, "A span of bool cannot cross the module boundary, since each would need checking");
			static_assert(!std::is_same_v<T, long double>, "long double is a different size in a module");
			static_assert(!std::is_same_v<T, wchar_t>, "wchar_t is a different size in a module");

			static constexpr uint64_t size = 8;
			static constexpr uint64_t align = 4;

			static bool Read(Memory in_memory, uint64_t in_address, std::span<const T>& out_value)
			{
				uint32_t data = 0;
				uint32_t count = 0;

				// Aligned as well as inside the memory, so the engine can use the values where they are
				if (!Layout<uint32_t>::Read(in_memory, in_address, data) ||
					!Layout<uint32_t>::Read(in_memory, in_address + 4, count) ||
					data % alignof(T) != 0 ||
					!IsInMemory(in_memory, data, static_cast<uint64_t>(count) * sizeof(T)))
				{
					return false;
				}

				const std::span<const T> values(reinterpret_cast<const T*>(in_memory.data() + data), count);

				if constexpr (std::is_floating_point_v<T>)
				{
					for (const T value : values)
					{
						if (!std::isfinite(value))
						{
							return false;
						}
					}
				}

				out_value = values;
				return true;
			}
		};

		constexpr uint64_t AlignUp(uint64_t in_value, uint64_t in_align)
		{
			return (in_value + in_align - 1) / in_align * in_align;
		}

		// Fields are found by Boost.PFR, so a plain struct needs no annotation. Each is placed the way
		// a C compiler places it, after the previous one and rounded up to its own alignment
		template <Struct T>
		struct Layout<T>
		{
			static_assert(std::is_trivially_copyable_v<T>, "A struct crossing the module boundary has to be trivially copyable");

			static constexpr size_t fieldCount = boost::pfr::tuple_size_v<T>;

			static_assert(fieldCount > 0, "An empty struct cannot cross the module boundary");

			template <size_t Index>
			using Field = Layout<std::remove_cv_t<boost::pfr::tuple_element_t<Index, T>>>;

			static constexpr std::array<uint64_t, fieldCount> offsets = []<size_t... Index>(std::index_sequence<Index...>)
			{
				std::array<uint64_t, fieldCount> result{};
				uint64_t offset = 0;
				((offset = AlignUp(offset, Field<Index>::align), result[Index] = offset, offset += Field<Index>::size), ...);
				return result;
			}(std::make_index_sequence<fieldCount>{});

			static constexpr uint64_t align = []<size_t... Index>(std::index_sequence<Index...>)
			{
				uint64_t largest = 1;
				((largest = Field<Index>::align > largest ? Field<Index>::align : largest), ...);
				return largest;
			}(std::make_index_sequence<fieldCount>{});

			static constexpr uint64_t size = AlignUp(offsets[fieldCount - 1] + Field<fieldCount - 1>::size, align);

			static bool Read(Memory in_memory, uint64_t in_address, T& out_value)
			{
				bool isValid = true;

				boost::pfr::for_each_field(out_value, [&](auto& in_field, size_t in_index)
				{
					using FieldType = std::remove_cvref_t<decltype(in_field)>;
					isValid = isValid && Layout<FieldType>::Read(in_memory, in_address + offsets[in_index], in_field);
				});

				return isValid;
			}

			// Padding between fields is left as it was, since nothing reads it
			static bool Write(WritableMemory in_memory, uint64_t in_address, const T& in_value)
			{
				bool isValid = true;

				boost::pfr::for_each_field(in_value, [&](const auto& in_field, size_t in_index)
				{
					using FieldType = std::remove_cvref_t<decltype(in_field)>;
					isValid = isValid && Layout<FieldType>::Write(in_memory, in_address + offsets[in_index], in_field);
				});

				return isValid;
			}
		};

		// --- Values passed as Wasm numbers rather than through memory ---

		template <typename T>
		struct Direct
		{
			static constexpr bool isDirect = false;
		};

		template <Number T>
		struct Direct<T>
		{
			static constexpr bool isDirect = true;

			// Anything up to 32 bits travels as an i32, widened by the module's compiler
			using Raw = std::conditional_t<
				std::is_floating_point_v<T>,
				T,
				std::conditional_t<
					sizeof(T) <= 4,
					std::conditional_t<std::is_signed_v<T>, int32_t, uint32_t>,
					std::conditional_t<std::is_signed_v<T>, int64_t, uint64_t>>>;

			static bool Decode(Raw in_raw, T& out_value)
			{
				if constexpr (std::is_same_v<T, bool>)
				{
					if (in_raw > 1)
					{
						return false;
					}

					out_value = in_raw == 1;
					return true;
				}
				else
				{
					if constexpr (std::is_floating_point_v<T>)
					{
						if (!std::isfinite(in_raw))
						{
							return false;
						}
					}

					// A narrower type has to fit, since the module could have passed any i32
					if constexpr (std::is_integral_v<T> && sizeof(T) < 4)
					{
						const int64_t value = static_cast<int64_t>(in_raw);

						if (value < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
							value > static_cast<int64_t>(std::numeric_limits<T>::max()))
						{
							return false;
						}
					}

					out_value = static_cast<T>(in_raw);
					return true;
				}
			}

			static Raw Encode(T in_value)
			{
				return static_cast<Raw>(in_value);
			}
		};

		template <Enum T>
		struct Direct<T>
		{
			static constexpr bool isDirect = true;

			using Underlying = std::underlying_type_t<T>;
			using Raw = typename Direct<Underlying>::Raw;

			static bool Decode(Raw in_raw, T& out_value)
			{
				Underlying value{};

				if (!Direct<Underlying>::Decode(in_raw, value) || !IsValidEnum<T>(value))
				{
					return false;
				}

				out_value = static_cast<T>(value);
				return true;
			}

			static Raw Encode(T in_value)
			{
				return Direct<Underlying>::Encode(static_cast<Underlying>(in_value));
			}
		};

		template <Struct T>
			requires(boost::pfr::tuple_size_v<T> == 1 && Direct<std::remove_cv_t<boost::pfr::tuple_element_t<0, T>>>::isDirect)
		struct Direct<T>
		{
			static constexpr bool isDirect = true;

			using FieldType = std::remove_cv_t<boost::pfr::tuple_element_t<0, T>>;
			using Raw = typename Direct<FieldType>::Raw;

			static bool Decode(Raw in_raw, T& out_value)
			{
				// Passed on its own a narrow number is widened by the module's compiler, but as the only field of a
				// struct the bits above it are left as they were, so they say nothing about the value
				if constexpr (std::is_same_v<FieldType, bool>)
				{
					in_raw = static_cast<Raw>(static_cast<uint8_t>(in_raw));
				}
				else if constexpr (std::is_integral_v<FieldType> && sizeof(FieldType) < 4)
				{
					in_raw = static_cast<Raw>(static_cast<FieldType>(in_raw));
				}
				else if constexpr (std::is_enum_v<FieldType> && sizeof(FieldType) < 4)
				{
					in_raw = static_cast<Raw>(static_cast<std::underlying_type_t<FieldType>>(in_raw));
				}

				return Direct<FieldType>::Decode(in_raw, boost::pfr::get<0>(out_value));
			}

			static Raw Encode(const T& in_value)
			{
				return Direct<FieldType>::Encode(boost::pfr::get<0>(in_value));
			}
		};

		// --- Parameters, as declared ---

		// Anything not passed directly travels as an address, which is an i32
		template <typename T>
		struct RawOf
		{
			using Type = uint32_t;
		};

		template <typename T>
			requires Direct<T>::isDirect
		struct RawOf<T>
		{
			using Type = typename Direct<T>::Raw;
		};

		template <typename T>
		struct Param
		{
			using Value = T;
			static constexpr bool needsMemory = !Direct<T>::isDirect;
			using Raw = typename RawOf<T>::Type;

			static bool Decode(Memory in_memory, Raw in_raw, T& out_value)
			{
				if constexpr (Direct<T>::isDirect)
				{
					return Direct<T>::Decode(in_raw, out_value);
				}
				else
				{
					return Layout<T>::Read(in_memory, in_raw, out_value);
				}
			}
		};

		// A reference is the address of the value in the module's memory, whatever the type
		template <typename T>
		struct Param<const T&>
		{
			using Value = T;
			static constexpr bool needsMemory = true;
			using Raw = uint32_t;

			static bool Decode(Memory in_memory, Raw in_raw, T& out_value)
			{
				return Layout<T>::Read(in_memory, in_raw, out_value);
			}
		};

		template <typename T>
		struct Param<T&>
		{
			static_assert(alwaysFalse<T>, "A module API function cannot take a non-const reference. Return the value instead");
		};

		template <typename T>
		struct Param<T*>
		{
			static_assert(alwaysFalse<T>, "A module API function cannot take a pointer, since a module's pointers mean nothing to the engine");
		};

		// --- Return values ---

		template <typename R>
		struct Return
		{
			// Written into the module's memory rather than returned as a Wasm number
			static constexpr bool isIndirect = !Direct<R>::isDirect;

			static_assert(isIndirect == false || Struct<R>, "A module API function can only return a number, a bool, an enum or a struct so far");

			using Result = std::conditional_t<
				isIndirect,
				wasmtime::Result<std::monostate, wasmtime::Trap>,
				wasmtime::Result<typename RawOf<R>::Type, wasmtime::Trap>>;
		};

		template <>
		struct Return<void>
		{
			static constexpr bool isIndirect = false;

			using Result = wasmtime::Result<std::monostate, wasmtime::Trap>;
		};

		// Returns zero if every argument is valid, otherwise which one was not, counting from one
		template <typename... Args, size_t... Index>
		size_t DecodeArguments(
			Memory in_memory,
			std::tuple<typename Param<Args>::Value...>& out_values,
			std::index_sequence<Index...>,
			typename Param<Args>::Raw... in_raw
		)
		{
			size_t invalid = 0;
			(void)((Param<Args>::Decode(in_memory, in_raw, std::get<Index>(out_values)) || (invalid = Index + 1, false)) && ...);
			return invalid;
		}

		inline const wasmtime::Memory* FindMemory(wasmtime::Caller& in_caller, std::optional<wasmtime::Extern>& out_export)
		{
			out_export = in_caller.get_export("memory");
			return out_export.has_value() ? std::get_if<wasmtime::Memory>(&*out_export) : nullptr;
		}

		// The function returns a struct the module cannot receive as numbers, so the module passes the
		// address to put it at before its own arguments, and the call itself returns nothing
		template <auto Function, typename R, typename... Args>
		wasmtime::Result<std::monostate> DefineReturningThroughMemory(
			wasmtime::Linker& in_linker,
			std::string_view in_module,
			std::string_view in_import,
			std::string_view in_name
		)
		{
			return in_linker.func_wrap(
				in_module,
				in_import,
				[in_name](wasmtime::Caller in_caller, uint32_t in_result, typename Param<Args>::Raw... in_raw) -> wasmtime::Result<std::monostate, wasmtime::Trap>
			{
				std::optional<wasmtime::Extern> exported;
				const wasmtime::Memory* found = FindMemory(in_caller, exported);

				if (found == nullptr)
				{
					return wasmtime::Trap(text::Format("{} needs the module to export its memory", in_name));
				}

				const wasmtime::Span<uint8_t> bytes = found->data(in_caller.context());
				const WritableMemory memory(bytes.data(), bytes.size());

				std::tuple<typename Param<Args>::Value...> values;
				const size_t invalid = DecodeArguments<Args...>(memory, values, std::index_sequence_for<Args...>{}, in_raw...);

				if (invalid != 0)
				{
					return wasmtime::Trap(text::Format("{} was given an invalid argument {}", in_name, invalid));
				}

				const R result = std::apply(Function, values);

				if (!Layout<R>::Write(memory, in_result, result))
				{
					return wasmtime::Trap(text::Format("{} was given somewhere outside the module's memory to put its result", in_name));
				}

				return std::monostate();
			}
			);
		}

		template <auto Function, typename R, typename... Args>
		wasmtime::Result<std::monostate> Define(
			wasmtime::Linker& in_linker,
			std::string_view in_module,
			std::string_view in_import,
			std::string_view in_name
		)
		{
			// Anything wrong with what the module passed traps the module rather than being trusted,
			// which stops it the same way as any other bug inside it would
			return in_linker.func_wrap(
				in_module,
				in_import,
				// The caller is only needed to reach the module's memory, which a function taking only numbers never does
				[in_name]([[maybe_unused]] wasmtime::Caller in_caller, typename Param<Args>::Raw... in_raw) -> typename Return<R>::Result
			{
				Memory memory;
				std::optional<wasmtime::Extern> exported;

				if constexpr ((Param<Args>::needsMemory || ...))
				{
					const wasmtime::Memory* found = FindMemory(in_caller, exported);

					if (found == nullptr)
					{
						return wasmtime::Trap(text::Format("{} needs the module to export its memory", in_name));
					}

					const wasmtime::Span<uint8_t> bytes = found->data(in_caller.context());
					memory = Memory(bytes.data(), bytes.size());
				}

				std::tuple<typename Param<Args>::Value...> values;
				const size_t invalid = DecodeArguments<Args...>(memory, values, std::index_sequence_for<Args...>{}, in_raw...);

				if (invalid != 0)
				{
					return wasmtime::Trap(text::Format("{} was given an invalid argument {}", in_name, invalid));
				}

				if constexpr (std::is_void_v<R>)
				{
					std::apply(Function, values);
					return std::monostate();
				}
				else
				{
					return Direct<R>::Encode(std::apply(Function, values));
				}
			}
			);
		}

		template <auto Function, typename R, typename... Args>
		constexpr DefineFunc Choose()
		{
			if constexpr (Return<R>::isIndirect)
			{
				return &DefineReturningThroughMemory<Function, R, Args...>;
			}
			else
			{
				return &Define<Function, R, Args...>;
			}
		}

		template <auto Function, typename R, typename... Args>
		constexpr DefineFunc DefineFor(R (*)(Args...))
		{
			return Choose<Function, R, Args...>();
		}

		template <auto Function, typename R, typename... Args>
		constexpr DefineFunc DefineFor(R (*)(Args...) noexcept)
		{
			return Choose<Function, R, Args...>();
		}
	}

	template <auto Function>
	constexpr Binding MakeBinding(std::string_view in_name, bool in_isForGenerators)
	{
		return Binding{ in_name, detail::DefineFor<Function>(Function), in_isForGenerators };
	}
}
