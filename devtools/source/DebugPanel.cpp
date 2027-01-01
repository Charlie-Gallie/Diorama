#include "DebugPanel.hpp"

#include "solar/client/DebugUiHook.hpp"
#include "solar/core/Log.hpp"
#include "solar/net/FakeConditions.hpp"
#include "solar/render/AtmosphereSettings.hpp"
#include "solar/render/Camera.hpp"
#include "solar/render/LightSettings.hpp"
#include "solar/render/PostSettings.hpp"
#include "solar/render/ShadingSettings.hpp"
#include "solar/world/Block.hpp"

#include <imgui.h>

#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>

namespace solar::devtools
{
	namespace
	{
		constexpr float panelWidth = 460.0f;
		constexpr float buttonWidth = 200.0f;

		// Reported for several densities, so one can be judged against the current framing
		constexpr int reportedDensities[] = { 40, 30, 20, 10 };

		// Without ImGui's own right-click menu, which would open over the one that resets a colour
		constexpr ImGuiColorEditFlags colourFlags = ImGuiColorEditFlags_Float | ImGuiColorEditFlags_NoOptions;

		void Hint(const char* in_text)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
			ImGui::TextWrapped("%s", in_text);
			ImGui::PopStyleColor();
		}

		// Follows any control to give it a right-click menu that puts just that value back
		template <typename T>
		void OfferReset(T& inout_value, const T& in_default)
		{
			ImGui::PushID(&inout_value);

			if (ImGui::BeginPopupContextItem("reset"))
			{
				if (ImGui::MenuItem("Reset to default", nullptr, false, inout_value != in_default))
				{
					inout_value = in_default;
				}

				ImGui::EndPopup();
			}

			ImGui::PopID();
		}

		// Puts a whole group back. in_label has to differ between groups shown together
		template <typename T>
		void DrawResetButton(const char* in_label, T& inout_settings)
		{
			ImGui::Spacing();

			if (ImGui::Button(in_label))
			{
				inout_settings = T{};
			}
		}

		// --- Player ---

		void DrawControls()
		{
			// clang-format off
			const char* const controls[][2] = {
				{ "WASD",                 "Walk. Hold A or D to turn as well" },
				{ "Space / Shift",        "Jump / sprint" },
				{ "Arrow keys",           "Look around without turning" },
				{ "Q / E",                "Turn the camera 45 degrees" },
				{ "Scroll, pinch, Z / X", "Zoom" },
				{ "Swipe sideways",       "Turn the camera a step (trackpad)" },
				{ "Hold Alt, middle drag", "Look around with the mouse" },
				{ "F",                    "Follow the player or fly freely" },
				{ "Right drag (flying)",  "Look, with WASD and Q / E to move" },
				{ "1 2 3 4",              "Smooth normals, shadows, AO, heatmap" },
				{ "F1",                   "Hide this panel" },
				{ "F11",                  "Fullscreen" },
			};
			// clang-format on

			if (ImGui::BeginTable("controls", 2, ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Keys", ImGuiTableColumnFlags_WidthStretch, 0.45f);
				ImGui::TableSetupColumn("Does", ImGuiTableColumnFlags_WidthStretch, 0.55f);

				for (const auto& row : controls)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextWrapped("%s", row[0]);
					ImGui::TableNextColumn();
					ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
					ImGui::TextWrapped("%s", row[1]);
					ImGui::PopStyleColor();
				}

				ImGui::EndTable();
			}
		}

		void DrawPlayerTab(DebugUiContext& inout_context)
		{
			ImGui::SeparatorText("Player");

			if (inout_context.hasPlayer == false)
			{
				Hint("No player. base/player spawns one once the terrain is there.");
			}
			else
			{
				const DVec3& position = inout_context.playerPosition;
				const DVec3& velocity = inout_context.playerVelocity;
				const double speed = std::hypot(velocity.x, velocity.z);
				constexpr double blocksPerMetre = static_cast<double>(world::voxelsPerMetre) / world::blockVoxels;

				ImGui::Text("Position   %.2f, %.2f, %.2f m", position.x, position.y, position.z);
				ImGui::Text("Block      %lld, %lld, %lld", static_cast<long long>(std::floor(position.x * blocksPerMetre)), static_cast<long long>(std::floor(position.y * blocksPerMetre)), static_cast<long long>(std::floor(position.z * blocksPerMetre)));
				ImGui::Text("Speed      %.2f m/s, %.2f up", speed, velocity.y);
				ImGui::Text("On ground  %s", inout_context.playerOnGround ? "yes" : "no");
			}

			ImGui::SeparatorText("Cursor");

			if (inout_context.cursorOnBlock)
			{
				const int64_t* block = inout_context.cursorBlock;

				ImGui::Text("Block      %lld, %lld, %lld", static_cast<long long>(block[0]), static_cast<long long>(block[1]), static_cast<long long>(block[2]));
				ImGui::Text("Type       %s", inout_context.cursorBlockName);
				ImGui::Text("Distance   %.2f m", inout_context.cursorDistance);
			}
			else
			{
				Hint("Not over the terrain.");
			}

			ImGui::Text("Clicks     %d left, %d right", inout_context.leftClicks, inout_context.rightClicks);
			ImGui::Text("Last on    %s", inout_context.clickedBlockName[0] != '\0' ? inout_context.clickedBlockName : "nothing");

			ImGui::SeparatorText("Controls");
			DrawControls();
		}

		// --- Camera ---

		void DrawFollowSettings(FollowCameraSettings& inout_follow)
		{
			const FollowCameraSettings defaults;

			// How far Q, E and a sideways swipe turn
			const float steps[] = { 45.0f, 90.0f };
			const char* const stepNames[] = { "45 deg", "90 deg" };

			int stepIndex = inout_follow.turnStepDegrees == steps[1] ? 1 : 0;

			if (ImGui::Combo("Turn step", &stepIndex, stepNames, 2))
			{
				inout_follow.turnStepDegrees = steps[stepIndex];
			}

			ImGui::DragFloat("Off-grid nudge", &inout_follow.turnOffsetDegrees, 0.1f, 0.0f, 20.0f, "%.1f deg");
			OfferReset(inout_follow.turnOffsetDegrees, defaults.turnOffsetDegrees);
			ImGui::DragFloat("Yaw", &inout_follow.yawDegrees, 0.5f, -360.0f, 360.0f, "%.1f deg");
			OfferReset(inout_follow.yawDegrees, defaults.yawDegrees);
			ImGui::DragFloat("Pitch", &inout_follow.pitchDegrees, 0.5f, -75.0f, 10.0f, "%.1f deg");
			OfferReset(inout_follow.pitchDegrees, defaults.pitchDegrees);
			ImGui::DragFloat("Height in view", &inout_follow.extent, 0.1f, 3.0f, 48.0f, "%.1f m");
			OfferReset(inout_follow.extent, defaults.extent);
			ImGui::DragFloat("Field of view", &inout_follow.fovYDegrees, 0.2f, 1.0f, 90.0f, "%.1f deg");
			OfferReset(inout_follow.fovYDegrees, defaults.fovYDegrees);
			Hint("A narrow field of view from further back is the near-orthographic look.");

			ImGui::SeparatorText("Walking");

			ImGui::Checkbox("WASD walks along the grid", &inout_follow.walkAlongGrid);
			OfferReset(inout_follow.walkAlongGrid, defaults.walkAlongGrid);
			Hint("One key follows a street or a wall. Looking diagonally, W is up and to the right. Off goes by the camera.");

			ImGui::BeginDisabled(inout_follow.walkAlongGrid);
			ImGui::Checkbox("Camera comes round behind you", &inout_follow.swingsBehind);
			OfferReset(inout_follow.swingsBehind, defaults.swingsBehind);

			ImGui::BeginDisabled(inout_follow.swingsBehind == false);
			ImGui::Checkbox("Only eight directions", &inout_follow.restsOnEightWays);
			OfferReset(inout_follow.restsOnEightWays, defaults.restsOnEightWays);
			ImGui::SliderFloat("Longest step aside", &inout_follow.tapTime, 0.05f, 0.5f, "%.2f s");
			OfferReset(inout_follow.tapTime, defaults.tapTime);
			Hint("Press A or D for less than this and the camera stays where it is.");
			ImGui::SliderFloat("Turning speed", &inout_follow.turnSpeed, 45.0f, 360.0f, "%.0f deg/s");
			OfferReset(inout_follow.turnSpeed, defaults.turnSpeed);
			Hint("While A or D is held on. Slower with W as well, for a wider circle.");
			ImGui::Checkbox("Line up with walls", &inout_follow.alignToWalls);
			OfferReset(inout_follow.alignToWalls, defaults.alignToWalls);
			ImGui::EndDisabled();
			ImGui::EndDisabled();

			ImGui::SeparatorText("Looking around");

			ImGui::Checkbox("Arrow keys spring back", &inout_follow.arrowsSpringBack);
			OfferReset(inout_follow.arrowsSpringBack, defaults.arrowsSpringBack);
			ImGui::Checkbox("Alt and middle drag spring back", &inout_follow.dragSpringsBack);
			OfferReset(inout_follow.dragSpringsBack, defaults.dragSpringsBack);
			Hint("Only a look around, which does not change the way WASD walks. Off turns the camera for good.");
			ImGui::Checkbox("Not until WASD changes", &inout_follow.looksStay);
			OfferReset(inout_follow.looksStay, defaults.looksStay);
			Hint("A look stays where you let go until you walk another way. Off springs back as soon as you let go.");

			ImGui::SeparatorText("Sliding the view");

			const auto drawSlide = [](const char* in_label, bool& inout_enabled, bool in_defaultEnabled, float& inout_strength, float in_defaultStrength)
			{
				ImGui::PushID(in_label);
				ImGui::Checkbox(in_label, &inout_enabled);
				OfferReset(inout_enabled, in_defaultEnabled);

				ImGui::BeginDisabled(inout_enabled == false);
				ImGui::SliderFloat("Strength", &inout_strength, 0.0f, 0.35f, "%.2f");
				OfferReset(inout_strength, in_defaultStrength);
				ImGui::EndDisabled();
				ImGui::PopID();
			};

			drawSlide("Look ahead", inout_follow.lookAhead, defaults.lookAhead, inout_follow.lookAheadStrength, defaults.lookAheadStrength);
			drawSlide("Lean to cursor", inout_follow.cursorLean, defaults.cursorLean, inout_follow.cursorLeanStrength, defaults.cursorLeanStrength);
			Hint("Ahead of where you walk, and towards the mouse. Strength is a fraction of the height in view.");

			ImGui::SeparatorText("Seeing through walls");

			ImGui::Checkbox("Open up the room you are in", &inout_follow.seeThrough);
			OfferReset(inout_follow.seeThrough, defaults.seeThrough);

			ImGui::BeginDisabled(inout_follow.seeThrough == false);
			ImGui::SliderFloat("Edge left of near walls", &inout_follow.wallEdge, 0.0f, 1.5f, "%.2f m");
			OfferReset(inout_follow.wallEdge, defaults.wallEdge);
			ImGui::SliderFloat("See past ways out", &inout_follow.seeAhead, 0.0f, 12.0f, "%.1f m");
			OfferReset(inout_follow.seeAhead, defaults.seeAhead);
			ImGui::SliderFloat("Outline of the room", &inout_follow.roomOutline, 0.0f, 1.0f, "%.2f");
			OfferReset(inout_follow.roomOutline, defaults.roomOutline);
			ImGui::EndDisabled();

			DrawResetButton("Reset camera", inout_follow);
		}

		void DrawPresets(DebugUiContext& inout_context)
		{
			for (int index = 0; index < inout_context.cameraPresetCount; ++index)
			{
				const CameraPreset& preset = inout_context.cameraPresets[index];

				if (index % 2 != 0)
				{
					ImGui::SameLine();
				}

				if (ImGui::Button(preset.name, ImVec2(buttonWidth, 0.0f)))
				{
					*inout_context.camera = preset.camera;

					if (inout_context.followPlayer != nullptr)
					{
						*inout_context.followPlayer = false;
					}
				}

				if (preset.hint != nullptr && ImGui::IsItemHovered())
				{
					ImGui::SetTooltip("%s", preset.hint);
				}
			}
		}

		void DrawFlyTransform(Camera& inout_camera)
		{
			// Edited in degrees because that is how the values are talked about, and converted back only
			// when they actually change
			float yawDegrees = glm::degrees(inout_camera.yaw);
			float pitchDegrees = glm::degrees(inout_camera.pitch);
			float fovYDegrees = glm::degrees(inout_camera.fovY);

			if (ImGui::DragFloat("Yaw", &yawDegrees, 0.5f, -360.0f, 360.0f, "%.1f deg"))
			{
				inout_camera.yaw = glm::radians(yawDegrees);
			}

			if (ImGui::DragFloat("Pitch", &pitchDegrees, 0.5f, -89.9f, 89.9f, "%.1f deg"))
			{
				inout_camera.pitch = glm::radians(pitchDegrees);
			}

			if (ImGui::DragFloat("Field of view", &fovYDegrees, 0.2f, 1.0f, 120.0f, "%.1f deg"))
			{
				inout_camera.fovY = glm::radians(fovYDegrees);
			}

			ImGui::DragFloat3("Position", &inout_camera.position.x, 0.05f, 0.0f, 0.0f, "%.2f m");
		}

		// The height the view covers, which is what decides how big a voxel is on screen
		float ViewHeight(const DebugUiContext& in_context, const Camera& in_camera)
		{
			if (in_context.followPlayer != nullptr && *in_context.followPlayer && in_context.follow != nullptr)
			{
				return in_context.follow->extent;
			}

			// Flying, the presets aim at the origin, so that is what the view is measured at
			return 2.0f * glm::length(in_camera.position) * glm::tan(in_camera.fovY * 0.5f);
		}

		void DrawFraming(const DebugUiContext& in_context, const Camera& in_camera)
		{
			const float viewMetres = ViewHeight(in_context, in_camera);

			ImGui::Text("Height in view   %6.2f m", viewMetres);
			ImGui::Text("Internal target  %d x %d", in_context.sceneWidth, in_context.sceneHeight);

			if (in_context.sceneHeight <= 0 || viewMetres <= 0.0f)
			{
				return;
			}

			const float pixelsPerMetre = in_context.sceneHeight / viewMetres;

			ImGui::Text("Pixels per metre %6.1f", pixelsPerMetre);
			ImGui::Spacing();

			// Above 1.0 the voxels are smaller than a pixel: detail that cannot be seen but still costs
			// memory. Below 1.0 the voxels are visible blocks
			ImGui::TextUnformatted("Voxels per pixel at this framing");

			for (const int density : reportedDensities)
			{
				const float voxelsPerPixel = density / pixelsPerMetre;

				// clang-format off
				ImGui::Text("  %2d vox/m   %5.2f  %s",
					density,
					voxelsPerPixel,
					voxelsPerPixel > 1.05f ? "(finer than the screen)"
						: voxelsPerPixel < 0.95f ? "(visible blocks)"
						: "(1:1)");
				// clang-format on
			}
		}

		// One block of text covering what it takes to reproduce the current view, so a setting worth
		// keeping can be copied out or logged
		void DrawSettingsText(const DebugUiContext& in_context, const Camera& in_camera)
		{
			const ShadingSettings shading = in_context.shading != nullptr ? *in_context.shading : ShadingSettings{};
			const LightSettings lights = in_context.lights != nullptr ? *in_context.lights : LightSettings{};

			char text[1024];

			// clang-format off
			std::snprintf(text, sizeof(text),
				"position   %.2f, %.2f, %.2f  metres\n"
				"yaw %.1f deg   pitch %.1f deg   fovY %.1f deg\n"
				"height in view %.2f m\n"
				"%s   radius %.2f   smooth above %.2f   axis tint %.2f\n"
				"key   %.1f az  %.1f el   %.3f, %.3f, %.3f  x %.2f\n"
				"sky   %.3f, %.3f, %.3f  x %.2f\n"
				"grnd  %.3f, %.3f, %.3f  x %.2f\n"
				"occlusion floor %.2f   exposure %.2f",
				in_camera.position.x, in_camera.position.y, in_camera.position.z,
				glm::degrees(in_camera.yaw), glm::degrees(in_camera.pitch), glm::degrees(in_camera.fovY),
				ViewHeight(in_context, in_camera),
				shading.smoothNormals ? "smooth normals" : "flat normals",
				shading.normalRadius, shading.normalFadeVoxels, shading.axisTint,
				glm::degrees(lights.keyAzimuth), glm::degrees(lights.keyElevation),
				lights.keyColour.x, lights.keyColour.y, lights.keyColour.z, lights.keyIntensity,
				lights.skyColour.x, lights.skyColour.y, lights.skyColour.z, lights.skyIntensity,
				lights.groundColour.x, lights.groundColour.y, lights.groundColour.z, lights.groundIntensity,
				lights.occlusionFloor, lights.exposure);
			// clang-format on

			ImGui::TextUnformatted(text);

			if (ImGui::Button("Copy", ImVec2(buttonWidth, 0.0f)))
			{
				ImGui::SetClipboardText(text);
			}

			ImGui::SameLine();

			// Logging puts it in the same place as everything else worth keeping from a run, rather than
			// only on the clipboard
			if (ImGui::Button("Log", ImVec2(buttonWidth, 0.0f)))
			{
				SOLAR_LOG_INFO(RENDER, "View settings\n{}", text);
			}
		}

		void DrawCameraTab(DebugUiContext& inout_context)
		{
			Camera& camera = *inout_context.camera;

			if (inout_context.followPlayer != nullptr)
			{
				int mode = *inout_context.followPlayer ? 0 : 1;

				ImGui::RadioButton("Follow the player", &mode, 0);
				ImGui::RadioButton("Fly freely  [F]", &mode, 1);

				*inout_context.followPlayer = mode == 0;
			}

			const bool following = inout_context.followPlayer != nullptr && *inout_context.followPlayer;

			if (following && inout_context.follow != nullptr)
			{
				ImGui::SeparatorText("Follow camera");
				DrawFollowSettings(*inout_context.follow);
			}
			else
			{
				ImGui::SeparatorText("Free camera");
				DrawFlyTransform(camera);
			}

			ImGui::SeparatorText("Presets");
			Hint("Fixed views around the origin for comparing looks. Choosing one flies the camera there.");
			DrawPresets(inout_context);

			if (ImGui::CollapsingHeader("Framing"))
			{
				DrawFraming(inout_context, camera);
			}

			if (ImGui::CollapsingHeader("Current settings"))
			{
				DrawSettingsText(inout_context, camera);
			}
		}

		// --- Rendering ---

		void DrawShading(ShadingSettings& inout_shading)
		{
			const ShadingSettings defaults;

			ImGui::Checkbox("Smooth normals  [1]", &inout_shading.smoothNormals);
			OfferReset(inout_shading.smoothNormals, defaults.smoothNormals);

			// Widening the radius is what removes the speckle a close-up shows: the
			// staircase is what the gradient picks up when it is measured too tightly.
			ImGui::BeginDisabled(inout_shading.smoothNormals == false);
			ImGui::DragFloat("Normal radius", &inout_shading.normalRadius, 0.05f, 0.5f, 8.0f, "%.2f voxels");
			OfferReset(inout_shading.normalRadius, defaults.normalRadius);
			ImGui::DragFloat("Smooth above", &inout_shading.normalFadeVoxels, 0.02f, 0.05f, 4.0f, "%.2f vox/px");
			OfferReset(inout_shading.normalFadeVoxels, defaults.normalFadeVoxels);
			ImGui::DragFloat("Concavity guard", &inout_shading.concavityGuard, 0.02f, 0.0f, 2.0f, "%.2f");
			OfferReset(inout_shading.concavityGuard, defaults.concavityGuard);
			ImGui::EndDisabled();

			ImGui::DragFloat("Axis tint", &inout_shading.axisTint, 0.01f, 0.0f, 1.0f, "%.2f");
			OfferReset(inout_shading.axisTint, defaults.axisTint);

			ImGui::Spacing();

			// Switched off one at a time, with the performance panel open, to see what each costs
			ImGui::Checkbox("Shadow rays  [2]", &inout_shading.shadows);
			OfferReset(inout_shading.shadows, defaults.shadows);
			ImGui::Checkbox("Ambient occlusion  [3]", &inout_shading.ambientOcclusion);
			OfferReset(inout_shading.ambientOcclusion, defaults.ambientOcclusion);

			ImGui::Spacing();

			// What each pixel cost rather than what it looks like. Read it alongside the switches
			// above: with shadows off, the steps left are the camera rays' own
			const char* const heatmapNames[] = { "Off", "Traversal steps", "Voxel reads" };
			static_assert(std::size(heatmapNames) == static_cast<size_t>(ShadingSettings::Heatmap::COUNT_));

			int heatmap = static_cast<int>(inout_shading.heatmap);
			if (ImGui::Combo("Heatmap  [4]", &heatmap, heatmapNames, static_cast<int>(std::size(heatmapNames))))
			{
				inout_shading.heatmap = static_cast<ShadingSettings::Heatmap>(heatmap);
			}

			ImGui::BeginDisabled(inout_shading.heatmap == ShadingSettings::Heatmap::OFF);
			ImGui::DragFloat("Heatmap scale", &inout_shading.heatmapScale, 1.0f, 8.0f, 4096.0f, "%.0f at red");
			OfferReset(inout_shading.heatmapScale, defaults.heatmapScale);
			ImGui::TextDisabled("Blue 0, green %.0f, yellow %.0f, white above %.0f", inout_shading.heatmapScale * 0.5f, inout_shading.heatmapScale * 0.75f, inout_shading.heatmapScale);
			ImGui::EndDisabled();
		}

		// Colours are linear, so the swatches read darker than the light they describe. Editing
		// them in sRGB would be friendlier for an artist, but it would also mean two numbers for
		// every colour, and the point of these sliders is to find the values by eye
		void DrawLights(LightSettings& inout_lights)
		{
			const LightSettings defaults;

			float azimuthDegrees = glm::degrees(inout_lights.keyAzimuth);
			float elevationDegrees = glm::degrees(inout_lights.keyElevation);

			if (ImGui::DragFloat("Key azimuth", &azimuthDegrees, 0.5f, -360.0f, 360.0f, "%.1f deg"))
			{
				inout_lights.keyAzimuth = glm::radians(azimuthDegrees);
			}
			OfferReset(inout_lights.keyAzimuth, defaults.keyAzimuth);

			// Below the horizon is allowed because it is occasionally what a scene wants, and
			// nothing breaks if the key comes from underneath
			if (ImGui::DragFloat("Key elevation", &elevationDegrees, 0.5f, -89.0f, 89.0f, "%.1f deg"))
			{
				inout_lights.keyElevation = glm::radians(elevationDegrees);
			}
			OfferReset(inout_lights.keyElevation, defaults.keyElevation);

			ImGui::ColorEdit3("Key colour", &inout_lights.keyColour.x, colourFlags);
			OfferReset(inout_lights.keyColour, defaults.keyColour);
			ImGui::DragFloat("Key intensity", &inout_lights.keyIntensity, 0.01f, 0.0f, 8.0f, "%.2f");
			OfferReset(inout_lights.keyIntensity, defaults.keyIntensity);

			// How softly the key gives out past the terminator. The control for small height
			// changes reading as a change in the surface rather than as a cut in it
			ImGui::DragFloat("Key wrap", &inout_lights.keyWrap, 0.01f, 0.0f, 1.0f, "%.2f");
			OfferReset(inout_lights.keyWrap, defaults.keyWrap);

			ImGui::Spacing();

			ImGui::ColorEdit3("Sky colour", &inout_lights.skyColour.x, colourFlags);
			OfferReset(inout_lights.skyColour, defaults.skyColour);
			ImGui::DragFloat("Sky intensity", &inout_lights.skyIntensity, 0.01f, 0.0f, 4.0f, "%.2f");
			OfferReset(inout_lights.skyIntensity, defaults.skyIntensity);

			ImGui::ColorEdit3("Ground colour", &inout_lights.groundColour.x, colourFlags);
			OfferReset(inout_lights.groundColour, defaults.groundColour);
			ImGui::DragFloat("Ground intensity", &inout_lights.groundIntensity, 0.01f, 0.0f, 4.0f, "%.2f");
			OfferReset(inout_lights.groundIntensity, defaults.groundIntensity);

			ImGui::DragFloat("Occlusion floor", &inout_lights.occlusionFloor, 0.01f, 0.0f, 1.0f, "%.2f");
			OfferReset(inout_lights.occlusionFloor, defaults.occlusionFloor);

			// The floor sets how dark a crevice can go, this sets what colour fills it. Zero is
			// the old flat darkening, so sliding it is the A/B
			ImGui::DragFloat("Occlusion bounce", &inout_lights.occlusionBounce, 0.02f, 0.0f, 4.0f, "%.2f");
			OfferReset(inout_lights.occlusionBounce, defaults.occlusionBounce);

			// The one light control that is a performance setting as much as a look one
			ImGui::DragFloat("Shadow range", &inout_lights.shadowRange, 1.0f, 0.0f, 300.0f, "%.0f m");
			OfferReset(inout_lights.shadowRange, defaults.shadowRange);

			// Detail smaller than this stops shadowing itself. The control for the stippling a
			// single hard ray leaves on anything with fine relief
			ImGui::DragFloat("Shadow skip", &inout_lights.shadowSkip, 0.002f, 0.0f, 0.3f, "%.3f m");
			OfferReset(inout_lights.shadowSkip, defaults.shadowSkip);

			ImGui::Spacing();

			// The one control that is not a light. Worth having beside them because the rig is
			// judged through it - a key that looks too hot is often just an exposure that is high
			ImGui::DragFloat("Exposure", &inout_lights.exposure, 0.01f, 0.05f, 8.0f, "%.2f");
			OfferReset(inout_lights.exposure, defaults.exposure);
		}

		void DrawAtmosphere(AtmosphereSettings& inout_atmosphere)
		{
			const AtmosphereSettings defaults;

			ImGui::ColorEdit3("Sky horizon", &inout_atmosphere.skyHorizon.x, colourFlags);
			OfferReset(inout_atmosphere.skyHorizon, defaults.skyHorizon);
			ImGui::ColorEdit3("Sky zenith", &inout_atmosphere.skyZenith.x, colourFlags);
			OfferReset(inout_atmosphere.skyZenith, defaults.skyZenith);

			ImGui::DragFloat("Fog density", &inout_atmosphere.fogDensity, 0.001f, 0.0f, 0.5f, "%.4f");
			OfferReset(inout_atmosphere.fogDensity, defaults.fogDensity);

			ImGui::Checkbox("Ground plane", &inout_atmosphere.groundEnabled);
			OfferReset(inout_atmosphere.groundEnabled, defaults.groundEnabled);

			ImGui::BeginDisabled(inout_atmosphere.groundEnabled == false);
			ImGui::ColorEdit3("Ground light", &inout_atmosphere.groundLight.x, colourFlags);
			OfferReset(inout_atmosphere.groundLight, defaults.groundLight);
			ImGui::ColorEdit3("Ground dark", &inout_atmosphere.groundDark.x, colourFlags);
			OfferReset(inout_atmosphere.groundDark, defaults.groundDark);
			ImGui::DragFloat("Ground tile", &inout_atmosphere.groundTileMetres, 0.05f, 0.1f, 32.0f, "%.2f m");
			OfferReset(inout_atmosphere.groundTileMetres, defaults.groundTileMetres);
			ImGui::EndDisabled();
		}

		void DrawPost(PostSettings& inout_post)
		{
			const PostSettings defaults;

			ImGui::Checkbox("Vignette", &inout_post.vignette);
			OfferReset(inout_post.vignette, defaults.vignette);

			ImGui::BeginDisabled(inout_post.vignette == false);
			ImGui::SliderFloat("Strength", &inout_post.vignetteStrength, 0.0f, 1.0f, "%.2f");
			OfferReset(inout_post.vignetteStrength, defaults.vignetteStrength);
			ImGui::EndDisabled();

			ImGui::SliderFloat("Frame blending", &inout_post.frameBlending, 0.0f, 0.95f, "%.2f");
			OfferReset(inout_post.frameBlending, defaults.frameBlending);

			// In steps, as every new size makes the textures again
			constexpr int lineStep = 60;
			int steps = inout_post.sceneLines / lineStep;

			if (ImGui::SliderInt("Resolution", &steps, 6, 18, std::to_string(inout_post.sceneLines).append(" lines").c_str()))
			{
				inout_post.sceneLines = steps * lineStep;
			}

			OfferReset(inout_post.sceneLines, defaults.sceneLines);
		}

		void DrawRenderingTab(DebugUiContext& inout_context)
		{
			ImGui::Text("Internal target  %d x %d", inout_context.sceneWidth, inout_context.sceneHeight);
			ImGui::Text("Instances        %d", inout_context.instanceCount);

			if (inout_context.startBenchmark != nullptr)
			{
				ImGui::BeginDisabled(inout_context.isBenchmarking);

				if (ImGui::Button(inout_context.isBenchmarking ? "Benchmarking..." : "Run benchmark", ImVec2(buttonWidth, 0.0f)))
				{
					*inout_context.startBenchmark = true;
				}

				ImGui::EndDisabled();

				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				{
					ImGui::SetTooltip("Times each shading feature from the Gameplay preset for about 30 s and logs the costs");
				}
			}

			if (inout_context.shading != nullptr && ImGui::CollapsingHeader("Shading", ImGuiTreeNodeFlags_DefaultOpen))
			{
				DrawShading(*inout_context.shading);
				DrawResetButton("Reset shading", *inout_context.shading);
			}

			if (inout_context.lights != nullptr && ImGui::CollapsingHeader("Lights"))
			{
				DrawLights(*inout_context.lights);
				DrawResetButton("Reset lights", *inout_context.lights);
			}

			if (inout_context.atmosphere != nullptr && ImGui::CollapsingHeader("Atmosphere"))
			{
				DrawAtmosphere(*inout_context.atmosphere);
				DrawResetButton("Reset atmosphere", *inout_context.atmosphere);
			}

			if (inout_context.post != nullptr && ImGui::CollapsingHeader("Post"))
			{
				DrawPost(*inout_context.post);
				DrawResetButton("Reset post", *inout_context.post);
			}
		}

		// Asks first, because it throws away everything tuned so far
		void DrawResetAll(bool& out_requested)
		{
			if (ImGui::Button("Reset all settings"))
			{
				ImGui::OpenPopup("reset all");
			}

			if (ImGui::BeginPopup("reset all"))
			{
				ImGui::TextUnformatted("Put every setting back to its default?");

				if (ImGui::Button("Reset"))
				{
					out_requested = true;
					ImGui::CloseCurrentPopup();
				}

				ImGui::SameLine();

				if (ImGui::Button("Cancel"))
				{
					ImGui::CloseCurrentPopup();
				}

				ImGui::EndPopup();
			}

			Hint("Settings are saved as you change them. Right-click one to reset only that.");
		}

		// --- World ---

		void DrawRadioRow(const char* const* in_names, int in_count, int* inout_index)
		{
			for (int index = 0; index < in_count; ++index)
			{
				if (index != 0)
				{
					ImGui::SameLine();
				}

				ImGui::RadioButton(in_names[index], inout_index, index);
			}
		}

		void DrawWorldTab(DebugUiContext& inout_context)
		{
			ImGui::SeparatorText("Terrain");
			ImGui::Text("Seed      %llu", static_cast<unsigned long long>(inout_context.seed));
			ImGui::Text("Chunks    %d with blocks in them", inout_context.chunkCount);
			ImGui::Text("Entities  %d", inout_context.entityCount);
			ImGui::Text(
				"Window    %d %d %d, %dx%dx%d chunks",
				inout_context.terrainMin[0], inout_context.terrainMin[1], inout_context.terrainMin[2],
				inout_context.terrainSize[0], inout_context.terrainSize[1], inout_context.terrainSize[2]
			);
			ImGui::Text("Pending   %d chunks", inout_context.pendingChunks);
			ImGui::Text("Last fill %.0f ms", inout_context.lastFillMilliseconds);
			Hint("The window follows the player, or where the fly camera looks, and fills in nearest first.");

			if (inout_context.regenerateTerrain != nullptr && ImGui::Button("Regenerate", ImVec2(buttonWidth, 0.0f)))
			{
				*inout_context.regenerateTerrain = true;
			}

			ImGui::SeparatorText("Modules");
			Hint("Saving a module's source rebuilds and reloads it. ms is what its OnTick takes, and MB the memory it has.");

			if (ImGui::BeginTable("modules", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Module");
				ImGui::TableSetupColumn("Builds");
				ImGui::TableSetupColumn("ms");
				ImGui::TableSetupColumn("MB");
				ImGui::TableHeadersRow();

				for (int index = 0; index < inout_context.moduleCount; ++index)
				{
					const DebugUiContext::Module& module = inout_context.modules[index];

					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(module.name);
					ImGui::TableNextColumn();

					if (module.isRunning)
					{
						ImGui::Text("%llu", static_cast<unsigned long long>(module.buildCount));
					}
					else
					{
						ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.35f, 1.0f), "stopped");
					}

					ImGui::TableNextColumn();
					ImGui::Text("%.2f", module.tickMilliseconds);
					ImGui::TableNextColumn();
					ImGui::Text("%.1f", static_cast<double>(module.memory) / (1024.0 * 1024.0));
				}

				ImGui::EndTable();
			}

			ImGui::SeparatorText("Test props");

			if (inout_context.showTestProps != nullptr)
			{
				ImGui::Checkbox("Show test props", inout_context.showTestProps);
			}

			if (inout_context.modelIndex != nullptr && inout_context.modelNames != nullptr)
			{
				ImGui::TextUnformatted("Model");
				ImGui::SameLine(110.0f);
				DrawRadioRow(inout_context.modelNames, inout_context.modelCount, inout_context.modelIndex);
			}
		}

		void DrawNetworkTab(DebugUiContext& inout_context)
		{
			ImGui::SeparatorText("Connection");
			ImGui::Text("Round trip  %.1f ms", inout_context.roundTripMilliseconds);
			ImGui::Text("Smoothing   %.1f ms", inout_context.smoothingMilliseconds);

			if (inout_context.fakeConditions != nullptr)
			{
				net::FakeConditions& conditions = *inout_context.fakeConditions;
				const net::FakeConditions defaults;

				Hint("Pretends the server is far away. Not saved.");
				ImGui::SliderFloat("Ping", &conditions.ping, 0.0f, 500.0f, "%.0f ms");
				OfferReset(conditions.ping, defaults.ping);
				ImGui::SliderFloat("Unevenness", &conditions.unevenness, 0.0f, 200.0f, "%.0f ms");
				OfferReset(conditions.unevenness, defaults.unevenness);
				ImGui::SliderFloat("Loss", &conditions.loss, 0.0f, 50.0f, "%.0f%%");
				OfferReset(conditions.loss, defaults.loss);

				if (ImGui::Button("Perfect", ImVec2(buttonWidth, 0.0f)))
				{
					conditions = defaults;
				}
			}

			ImGui::SeparatorText("Messages");

			if (ImGui::BeginTable("messages", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Message");
				ImGui::TableSetupColumn("A second");
				ImGui::TableSetupColumn("Bytes a second");
				ImGui::TableSetupColumn("In all");
				ImGui::TableHeadersRow();

				for (int index = 0; index < inout_context.messageCount; ++index)
				{
					const DebugUiContext::Message& message = inout_context.messages[index];

					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::Text("%s %s", message.isSent ? "Sent" : "Got", message.name);
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", message.perSecond);
					ImGui::TableNextColumn();
					ImGui::Text("%.0f", message.bytesPerSecond);
					ImGui::TableNextColumn();
					ImGui::Text("%llu", static_cast<unsigned long long>(message.total));
				}

				ImGui::EndTable();
			}
		}
	}

	void DrawDebugPanel(DebugUiContext& inout_context)
	{
		if (inout_context.camera == nullptr)
		{
			return;
		}

		// Down the right-hand edge, out of the overlay's way, and a fixed height rather than
		// auto-resizing so a tall tab scrolls instead of running off the bottom of the window
		const ImGuiViewport* viewport = ImGui::GetMainViewport();

		ImGui::SetNextWindowPos(
			ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - panelWidth - 10.0f, viewport->WorkPos.y + 10.0f),
			ImGuiCond_FirstUseEver
		);

		ImGui::SetNextWindowSize(ImVec2(panelWidth, viewport->WorkSize.y - 20.0f), ImGuiCond_FirstUseEver);
		ImGui::Begin("Debug  (F1 hides)###DebugPanelTabs");

		// A position saved from a larger window can leave the panel off screen, so pull it back in
		const ImVec2 position = ImGui::GetWindowPos();
		const ImVec2 size = ImGui::GetWindowSize();
		const float maxX = viewport->WorkPos.x + viewport->WorkSize.x - size.x;
		const float maxY = viewport->WorkPos.y + viewport->WorkSize.y - ImGui::GetFrameHeight();
		const ImVec2 clamped(std::fmax(viewport->WorkPos.x, std::fmin(position.x, maxX)), std::fmax(viewport->WorkPos.y, std::fmin(position.y, maxY)));

		if (clamped.x != position.x || clamped.y != position.y)
		{
			ImGui::SetWindowPos(clamped);
		}

		// Fields take what is left after room for a label, so labels are never cut off however the
		// window is sized or the font scaled
		ImGui::PushItemWidth(-ImGui::GetFontSize() * 8.0f);

		if (inout_context.resetSettings != nullptr)
		{
			DrawResetAll(*inout_context.resetSettings);
		}

		if (ImGui::BeginTabBar("tabs"))
		{
			if (ImGui::BeginTabItem("Player"))
			{
				DrawPlayerTab(inout_context);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Camera"))
			{
				DrawCameraTab(inout_context);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Rendering"))
			{
				DrawRenderingTab(inout_context);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("World"))
			{
				DrawWorldTab(inout_context);
				ImGui::EndTabItem();
			}

			if (ImGui::BeginTabItem("Network"))
			{
				DrawNetworkTab(inout_context);
				ImGui::EndTabItem();
			}

			ImGui::EndTabBar();
		}

		ImGui::PopItemWidth();
		ImGui::End();
	}
}
