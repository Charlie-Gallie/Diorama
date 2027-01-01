#pragma once

namespace solar
{
	class Console;
	struct ConsoleSettings;
}

namespace solar::devtools
{
	void DrawConsoleWindow(Console& inout_console, ConsoleSettings& inout_settings);
}
