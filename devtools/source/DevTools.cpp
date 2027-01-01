#include "solar/devtools/DevTools.hpp"

#include "ConsoleWindow.hpp"
#include "DebugPanel.hpp"
#include "Performance.hpp"
#include "solar/client/DebugUiHook.hpp"

namespace solar::devtools
{
	void DrawAll(DebugUiContext& inout_context)
	{
		DrawPerformancePanel();

		if (inout_context.isPanelVisible == nullptr || *inout_context.isPanelVisible)
		{
			DrawDebugPanel(inout_context);
		}

		if (inout_context.console != nullptr && inout_context.consoleSettings != nullptr)
		{
			DrawConsoleWindow(*inout_context.console, *inout_context.consoleSettings);
		}
	}
}
