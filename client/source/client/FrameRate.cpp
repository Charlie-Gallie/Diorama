#include "client/FrameRate.hpp"

#include <imgui.h>

namespace solar
{
namespace
{
constexpr float MARGIN = 10.0f;
constexpr float BACKGROUND_OPACITY = 0.45f;
constexpr float MILLISECONDS_PER_SECOND = 1000.0f;
}

void DrawFrameRate(DebugUiContext& inout_context)
{
	if (inout_context.isFrameRateVisible == false)
	{
		return;
	}

	constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
		ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

	ImGui::SetNextWindowBgAlpha(BACKGROUND_OPACITY);
	ImGui::SetNextWindowPos(ImVec2(MARGIN, MARGIN));

	if (ImGui::Begin("Frame Rate", nullptr, FLAGS))
	{
		// An average over the last 60 frames, as a single one jumps about too much to read.
		const float framesPerSecond = ImGui::GetIO().Framerate;

		if (framesPerSecond > 0.0f)
		{
			ImGui::Text("%.0f FPS  %.1f ms", framesPerSecond, MILLISECONDS_PER_SECOND / framesPerSecond);
		}
	}

	ImGui::End();
}
}
