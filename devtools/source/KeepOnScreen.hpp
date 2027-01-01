#pragma once

namespace solar::devtools
{
	// Between Begin and End. A position saved from a larger game window can leave a panel out of sight, so this pulls it back in
	void KeepOnScreen();
}
