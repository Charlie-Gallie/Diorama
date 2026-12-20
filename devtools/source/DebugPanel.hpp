#pragma once

namespace solar
{
	struct DebugUiContext;
}

namespace solar::devtools
{
	// One window with a tab per subject: the player, the camera, rendering and the world
	void DrawDebugPanel(DebugUiContext& inout_context);
}
