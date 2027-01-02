#pragma once

#include "solar/client/DebugUiHook.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace solar
{
struct ClientConfig
{
	const char* windowTitle = "Solar Engine";

	// The folder its worlds are kept in, among those of the user's other programs.
	const char* gameName = "Solar Engine";
	int32_t windowWidth = 1280;
	int32_t windowHeight = 720;

	// Unless --windowed is on the command line, which can say how large too, as --windowed=640x360
	bool startsMaximised = false;

	// The packages to run, in order, each a folder in game/
	std::span<const std::string_view> packages;

	DebugUiCallback debugUi = nullptr;

	// The command line as main received it, program name first
	int argumentCount = 0;
	const char* const* arguments = nullptr;
};

// Runs the game, with a server of its own in the same process, until it is closed. Returns what main should
int RunClient(const ClientConfig& in_config);
}
