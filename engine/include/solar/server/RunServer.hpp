#pragma once

#include <span>
#include <string_view>

namespace solar
{
struct ServerConfig
{
	// The folder its worlds are kept in, among those of the user's other programs.
	const char* gameName = "Solar Engine";

	// The packages to run, in order, each a folder in game/
	std::span<const std::string_view> packages;

	// The command line as main received it, program name first
	int argumentCount = 0;
	const char* const* arguments = nullptr;
};

// Runs a server by itself until it is told to stop with Ctrl+C. Returns what main should
int RunServer(const ServerConfig& in_config);
}
