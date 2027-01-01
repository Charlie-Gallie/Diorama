#pragma once

#include "solar/client/Console.hpp"
#include "solar/render/AtmosphereSettings.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/LightSettings.hpp"
#include "solar/render/PostSettings.hpp"
#include "solar/render/ShadingSettings.hpp"

#include <string>

namespace solar
{
	// Everything the debug panel can change that is worth keeping between runs
	struct DebugSettings
	{
		ShadingSettings shading;
		LightSettings lights;
		AtmosphereSettings atmosphere;
		PostSettings post;
		FollowCameraSettings follow;
		ConsoleSettings console;

		bool showTestProps = true;

		// Which test model stands at the origin
		int modelIndex = 1;
	};

	// One "name = value" line for each setting that differs from its default. The rest are left out, so
	// a default improved in the code still reaches someone who never touched it
	std::string WriteDebugSettings(const DebugSettings& in_settings);

	// Reads what WriteDebugSettings wrote over the top of inout_settings. A line that makes no sense is
	// reported and skipped, and a name that no longer exists is skipped, so an old file still loads. Returns how many settings it read
	int ReadDebugSettings(const std::string& in_text, DebugSettings& inout_settings);

	// The same, to and from the settings file beside the executable. No file yet is not a failure
	void LoadDebugSettings(DebugSettings& inout_settings);
	void SaveDebugSettings(const std::string& in_text);
}
