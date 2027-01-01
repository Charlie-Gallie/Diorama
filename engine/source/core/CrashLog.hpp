#pragma once

namespace solar::log
{
	// From here on a crash logs what went wrong and where before the program closes. Only on Windows so far,
	// and not with a debugger attached, which stops there itself
	void LogCrashes();
}
