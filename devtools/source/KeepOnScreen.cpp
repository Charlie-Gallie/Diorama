#include "KeepOnScreen.hpp"

#include <imgui.h>

#include <cmath>

namespace solar::devtools
{
	void KeepOnScreen()
	{
		const ImGuiViewport* const viewport = ImGui::GetMainViewport();
		const ImVec2 position = ImGui::GetWindowPos();
		const ImVec2 size = ImGui::GetWindowSize();
		const float maxX = viewport->WorkPos.x + viewport->WorkSize.x - size.x;
		const float maxY = viewport->WorkPos.y + viewport->WorkSize.y - ImGui::GetFrameHeight();
		const ImVec2 clamped(std::fmax(viewport->WorkPos.x, std::fmin(position.x, maxX)), std::fmax(viewport->WorkPos.y, std::fmin(position.y, maxY)));

		if (clamped.x != position.x || clamped.y != position.y)
		{
			ImGui::SetWindowPos(clamped);
		}
	}
}
