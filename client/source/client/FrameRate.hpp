#pragma once

#include "solar/client/DebugUiHook.hpp"

namespace solar
{
// Shows the frames per second in a corner once F3 has been pressed.
// It takes the place of the debug UI in builds without one, until there is a GUI of our own to do it.
void DrawFrameRate(DebugUiContext& inout_context);
}
