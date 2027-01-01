#include "client/DebugSettings.hpp"

#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"

#include <array>
#include <charconv>
#include <cmath>
#include <string_view>
#include <unordered_map>

namespace solar
{
	namespace
	{
		constexpr const char* settingsPath = "debug_settings.ini";

		// The one list of what is saved. Calls in_visit with each setting's name and that setting in both
		// of the settings given, so reading and writing cannot disagree. A new setting needs a line here.
		//
		// Left out on purpose: the heatmap, whose point is to be looked at and turned off again
		template <typename First, typename Second, typename Visitor>
		void VisitSettings(First& inout_a, Second& inout_b, Visitor&& in_visit)
		{
#define SOLAR_VISIT_SETTING(member) in_visit(#member, inout_a.member, inout_b.member)
			SOLAR_VISIT_SETTING(shading.smoothNormals);
			SOLAR_VISIT_SETTING(shading.normalRadius);
			SOLAR_VISIT_SETTING(shading.normalFadeVoxels);
			SOLAR_VISIT_SETTING(shading.shadows);
			SOLAR_VISIT_SETTING(shading.ambientOcclusion);
			SOLAR_VISIT_SETTING(shading.axisTint);
			SOLAR_VISIT_SETTING(shading.concavityGuard);
			SOLAR_VISIT_SETTING(shading.heatmapScale);

			SOLAR_VISIT_SETTING(lights.keyAzimuth);
			SOLAR_VISIT_SETTING(lights.keyElevation);
			SOLAR_VISIT_SETTING(lights.keyColour);
			SOLAR_VISIT_SETTING(lights.keyIntensity);
			SOLAR_VISIT_SETTING(lights.keyWrap);
			SOLAR_VISIT_SETTING(lights.skyColour);
			SOLAR_VISIT_SETTING(lights.skyIntensity);
			SOLAR_VISIT_SETTING(lights.groundColour);
			SOLAR_VISIT_SETTING(lights.groundIntensity);
			SOLAR_VISIT_SETTING(lights.occlusionFloor);
			SOLAR_VISIT_SETTING(lights.occlusionBounce);
			SOLAR_VISIT_SETTING(lights.shadowRange);
			SOLAR_VISIT_SETTING(lights.shadowSkip);
			SOLAR_VISIT_SETTING(lights.exposure);

			SOLAR_VISIT_SETTING(atmosphere.skyHorizon);
			SOLAR_VISIT_SETTING(atmosphere.skyZenith);
			SOLAR_VISIT_SETTING(atmosphere.fogDensity);
			SOLAR_VISIT_SETTING(atmosphere.groundEnabled);
			SOLAR_VISIT_SETTING(atmosphere.groundLight);
			SOLAR_VISIT_SETTING(atmosphere.groundDark);
			SOLAR_VISIT_SETTING(atmosphere.groundTileMetres);

			SOLAR_VISIT_SETTING(post.vignette);
			SOLAR_VISIT_SETTING(post.vignetteStrength);
			SOLAR_VISIT_SETTING(post.frameBlending);
			SOLAR_VISIT_SETTING(post.sceneLines);

			SOLAR_VISIT_SETTING(follow.yawDegrees);
			SOLAR_VISIT_SETTING(follow.pitchDegrees);
			SOLAR_VISIT_SETTING(follow.extent);
			SOLAR_VISIT_SETTING(follow.fovYDegrees);
			SOLAR_VISIT_SETTING(follow.turnStepDegrees);
			SOLAR_VISIT_SETTING(follow.turnOffsetDegrees);
			SOLAR_VISIT_SETTING(follow.walkAlongGrid);
			SOLAR_VISIT_SETTING(follow.swingsBehind);
			SOLAR_VISIT_SETTING(follow.tapTime);
			SOLAR_VISIT_SETTING(follow.turnSpeed);
			SOLAR_VISIT_SETTING(follow.restsOnEightWays);
			SOLAR_VISIT_SETTING(follow.alignToWalls);
			SOLAR_VISIT_SETTING(follow.arrowsSpringBack);
			SOLAR_VISIT_SETTING(follow.dragSpringsBack);
			SOLAR_VISIT_SETTING(follow.looksStay);
			SOLAR_VISIT_SETTING(follow.lookAhead);
			SOLAR_VISIT_SETTING(follow.lookAheadStrength);
			SOLAR_VISIT_SETTING(follow.cursorLean);
			SOLAR_VISIT_SETTING(follow.cursorLeanStrength);
			SOLAR_VISIT_SETTING(follow.seeThrough);
			SOLAR_VISIT_SETTING(follow.wallEdge);
			SOLAR_VISIT_SETTING(follow.seeAhead);
			SOLAR_VISIT_SETTING(follow.roomOutline);

			SOLAR_VISIT_SETTING(console.showDetails);
			SOLAR_VISIT_SETTING(console.showCore);
			SOLAR_VISIT_SETTING(console.showPlatform);
			SOLAR_VISIT_SETTING(console.showRender);
			SOLAR_VISIT_SETTING(console.showModules);
			SOLAR_VISIT_SETTING(console.showWorld);
			SOLAR_VISIT_SETTING(console.showNetwork);
			SOLAR_VISIT_SETTING(console.showCommands);

			SOLAR_VISIT_SETTING(showTestProps);
			SOLAR_VISIT_SETTING(modelIndex);
#undef SOLAR_VISIT_SETTING
		}

		// to_chars writes the shortest text that reads back as exactly the same number
		template <typename Number>
		void AppendNumber(std::string& inout_text, Number in_value)
		{
			std::array<char, 64> digits;
			const auto result = std::to_chars(digits.data(), digits.data() + digits.size(), in_value);
			inout_text.append(digits.data(), result.ptr);
		}

		void AppendValue(std::string& inout_text, bool in_value) { inout_text += in_value ? "true" : "false"; }
		void AppendValue(std::string& inout_text, int in_value) { AppendNumber(inout_text, in_value); }
		void AppendValue(std::string& inout_text, float in_value) { AppendNumber(inout_text, in_value); }

		void AppendValue(std::string& inout_text, const Vec3& in_value)
		{
			AppendNumber(inout_text, in_value.x);
			inout_text += ' ';
			AppendNumber(inout_text, in_value.y);
			inout_text += ' ';
			AppendNumber(inout_text, in_value.z);
		}

		std::string_view Trim(std::string_view in_text)
		{
			const size_t first = in_text.find_first_not_of(" \t\r");

			if (first == std::string_view::npos)
			{
				return {};
			}

			return in_text.substr(first, in_text.find_last_not_of(" \t\r") - first + 1);
		}

		// Each of these leaves the value alone and returns false unless the whole text was understood
		bool ParseValue(std::string_view in_text, bool& out_value)
		{
			if (in_text != "true" && in_text != "false")
			{
				return false;
			}

			out_value = in_text == "true";
			return true;
		}

		bool ParseValue(std::string_view in_text, int& out_value)
		{
			int value = 0;
			const char* const end = in_text.data() + in_text.size();
			const auto result = std::from_chars(in_text.data(), end, value);

			if (result.ec != std::errc{} || result.ptr != end)
			{
				return false;
			}

			out_value = value;
			return true;
		}

		bool ParseValue(std::string_view in_text, float& out_value)
		{
			float value = 0.0f;
			const char* const end = in_text.data() + in_text.size();
			const auto result = std::from_chars(in_text.data(), end, value);

			// from_chars accepts "nan" and "inf", which would spread through everything drawn
			if (result.ec != std::errc{} || result.ptr != end || std::isfinite(value) == false)
			{
				return false;
			}

			out_value = value;
			return true;
		}

		bool ParseValue(std::string_view in_text, Vec3& out_value)
		{
			Vec3 value = { 0.0f, 0.0f, 0.0f };

			for (int axis = 0; axis < 3; ++axis)
			{
				const size_t split = axis < 2 ? in_text.find(' ') : in_text.size();

				if (split == std::string_view::npos || ParseValue(in_text.substr(0, split), value[axis]) == false)
				{
					return false;
				}

				in_text = axis < 2 ? Trim(in_text.substr(split)) : std::string_view{};
			}

			out_value = value;
			return true;
		}
	}

	std::string WriteDebugSettings(const DebugSettings& in_settings)
	{
		const DebugSettings defaults;
		std::string text;

		VisitSettings(in_settings, defaults, [&](const char* in_name, const auto& in_value, const auto& in_default)
		{
			if (in_value != in_default)
			{
				text += in_name;
				text += " = ";
				AppendValue(text, in_value);
				text += '\n';
			}
		});

		return text;
	}

	int ReadDebugSettings(const std::string& in_text, DebugSettings& inout_settings)
	{
		std::unordered_map<std::string_view, std::string_view> values;
		std::string_view remaining = in_text;

		while (remaining.empty() == false)
		{
			const size_t lineEnd = remaining.find('\n');
			const std::string_view line = remaining.substr(0, lineEnd);
			remaining = lineEnd == std::string_view::npos ? std::string_view{} : remaining.substr(lineEnd + 1);

			const size_t equals = line.find('=');

			if (equals != std::string_view::npos)
			{
				values[Trim(line.substr(0, equals))] = Trim(line.substr(equals + 1));
			}
		}

		int count = 0;

		VisitSettings(inout_settings, inout_settings, [&](const char* in_name, auto& out_value, auto&)
		{
			const auto found = values.find(in_name);

			if (found == values.end())
			{
				return;
			}

			if (ParseValue(found->second, out_value))
			{
				++count;
			}
			else
			{
				SOLAR_LOG_WARN(CORE, "Ignoring the setting {}, which cannot be read as {}", found->first, found->second);
			}
		});

		return count;
	}

	void LoadDebugSettings(DebugSettings& inout_settings)
	{
		int64_t time = 0;

		// Asked first because reading a missing file is logged as an error
		if (filesystem::GetModifiedTime(settingsPath, time) != Error::NONE)
		{
			return;
		}

		filesystem::Buffer buffer;

		if (filesystem::ReadFile(settingsPath, buffer) != Error::NONE)
		{
			return;
		}

		ReadDebugSettings(std::string(reinterpret_cast<const char*>(buffer.data), buffer.bytes), inout_settings);
	}

	void SaveDebugSettings(const std::string& in_text)
	{
		// Already logged, and losing a slider position is no reason to stop
		(void)filesystem::WriteFile(settingsPath, in_text.data(), in_text.size());
	}
}
