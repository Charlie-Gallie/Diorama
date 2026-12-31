#include "solar/server/RunServer.hpp"

#include <array>
#include <string_view>

int main(int argc, char* argv[])
{
	constexpr std::array<std::string_view, 1> packages = { "base" };

	return solar::RunServer({ .packages = packages, .argumentCount = argc, .arguments = argv });
}
