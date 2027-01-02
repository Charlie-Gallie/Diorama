#include "solar/client/RunClient.hpp"

#if SOLAR_DEBUG_TOOLS_ENABLED
	#include "solar/devtools/DevTools.hpp"
#endif

#include <array>
#include <string_view>

int main(int argc, char* argv[])
{
	constexpr std::array<std::string_view, 1> packages = { "base" };

	solar::ClientConfig config;
	config.argumentCount = argc;
	config.arguments = argv;
	config.windowTitle = "Diorama";
	config.gameName = "Diorama";
	config.windowWidth = 1280;
	config.windowHeight = 720;
	config.startsMaximised = true;
	config.packages = packages;
#if SOLAR_DEBUG_TOOLS_ENABLED
	config.debugUi = solar::devtools::DrawAll;
#endif

	return solar::RunClient(config);
}
