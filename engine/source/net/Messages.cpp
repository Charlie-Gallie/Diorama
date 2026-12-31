#include "net/Messages.hpp"

#include "net/Encoding.hpp"

#include <cstddef>
#include <utility>

namespace solar::net
{
	namespace
	{
		template <typename Variant>
		void EncodeAny(const Variant& in_message, std::vector<uint8_t>& out_bytes)
		{
			static_assert(std::variant_size_v<Variant> <= 256, "Which message it is travels as one byte");

			out_bytes.clear();
			out_bytes.push_back(static_cast<uint8_t>(in_message.index()));
			std::visit([&](const auto& in_value) { Write(in_value, out_bytes); }, in_message);
		}

		template <typename Variant>
		bool DecodeAny(std::span<const uint8_t> in_bytes, Variant& out_message)
		{
			uint8_t which = 0;

			if (Read(in_bytes, which) == false)
			{
				return false;
			}

			bool isValid = false;

			[&]<size_t... Index>(std::index_sequence<Index...>)
			{
				((which == Index ? static_cast<void>(isValid = Read(in_bytes, out_message.template emplace<Index>())) : static_cast<void>(0)), ...);
			}(std::make_index_sequence<std::variant_size_v<Variant>>{});

			return isValid && in_bytes.empty();
		}
	}

	void Encode(const ToServer& in_message, std::vector<uint8_t>& out_bytes) { EncodeAny(in_message, out_bytes); }
	void Encode(const ToClient& in_message, std::vector<uint8_t>& out_bytes) { EncodeAny(in_message, out_bytes); }

	bool Decode(std::span<const uint8_t> in_bytes, ToServer& out_message) { return DecodeAny(in_bytes, out_message); }
	bool Decode(std::span<const uint8_t> in_bytes, ToClient& out_message) { return DecodeAny(in_bytes, out_message); }
}
