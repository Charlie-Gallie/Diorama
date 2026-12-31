#pragma once

#include "net/Connection.hpp"
#include "net/Messages.hpp"
#include "solar/core/Log.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace solar::net
{
	// How much of one kind of message there has been
	struct Traffic
	{
		std::string_view name;
		uint64_t count = 0;
		uint64_t bytes = 0;
	};

	// A connection that speaks in messages rather than bytes
	template <typename Sends, typename Receives>
	class Endpoint
	{
	public:
		// The connection has to outlive this
		void Connect(Connection& inout_connection) { connection = &inout_connection; }

		bool IsOpen() const { return connection != nullptr && connection->IsOpen(); }

		void Close()
		{
			if (connection != nullptr)
			{
				connection->Close();
			}
		}

		template <typename Message>
		void Send(Message in_message)
		{
			if (IsOpen() == false)
			{
				return;
			}

			const Sends message(std::move(in_message));
			Encode(message, bytes);
			Count(sent[message.index()], bytes.size());
			connection->Send(Message::lane, bytes);
		}

		// The next message that has arrived. False once there are no more for now. One that makes no sense ends the
		// connection, as there is no telling what else is wrong at the other end
		[[nodiscard]] bool Receive(Receives& out_message)
		{
			if (connection == nullptr || hasFailed || connection->Receive(bytes) == false)
			{
				return false;
			}

			if (Decode(bytes, out_message) == false)
			{
				SOLAR_LOG_WARN(NETWORK, "A message of {} bytes made no sense, so the connection was closed", bytes.size());
				hasFailed = true;
				connection->Close();
				return false;
			}

			Count(received[out_message.index()], bytes.size());
			return true;
		}

		const auto& GetSent() const { return sent; }
		const auto& GetReceived() const { return received; }

	private:
		template <typename Variant>
		static constexpr auto NoTraffic()
		{
			return []<size_t... Index>(std::index_sequence<Index...>)
			{
				return std::array<Traffic, sizeof...(Index)>{ Traffic{ .name = std::variant_alternative_t<Index, Variant>::name }... };
			}(std::make_index_sequence<std::variant_size_v<Variant>>{});
		}

		static void Count(Traffic& inout_traffic, size_t in_bytes)
		{
			++inout_traffic.count;
			inout_traffic.bytes += in_bytes;
		}

		Connection* connection = nullptr;
		bool hasFailed = false;

		// Kept between messages so that each is not an allocation of its own
		std::vector<uint8_t> bytes;

		std::array<Traffic, std::variant_size_v<Sends>> sent = NoTraffic<Sends>();
		std::array<Traffic, std::variant_size_v<Receives>> received = NoTraffic<Receives>();
	};

	using ClientEndpoint = Endpoint<ToServer, ToClient>;
	using ServerEndpoint = Endpoint<ToClient, ToServer>;
}
