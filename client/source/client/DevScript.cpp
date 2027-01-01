#include "client/DevScript.hpp"

#include "client/DebugSettings.hpp"
#include "solar/core/Filesystem.hpp"
#include "solar/core/Log.hpp"
#include "solar/text/Format.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace solar
{
namespace
{
constexpr double framesPerSecond = 1.0 / world::tickSeconds;

// A walk ends this close, or after this many frames without coming any closer
constexpr double closeEnough = 0.02;
constexpr int framesUntilStuck = 20;

// How far one tick walks at most, so the last step is only as long as it needs to be
constexpr double walkPerTick = 4.5 * world::tickSeconds;

constexpr int framesToLand = 60;

struct Shape
{
	std::string_view name;
	size_t words;
	bool isNumeric;
};

constexpr size_t anyWords = static_cast<size_t>(-1);

constexpr Shape shapes[] = {
	{ "teleport", 3, true },
	{ "walk", 2, true },
	{ "sprint", 2, true },
	{ "hold", 2, true },
	{ "arrows", 2, true },
	{ "drag", 2, true },
	{ "jump", 0, false },
	{ "camera", 3, true },
	{ "turn", 1, true },
	{ "orbit", 2, true },
	{ "set", 2, false },
	{ "point", 2, true },
	{ "click", 1, false },
	{ "pick", 0, false },
	{ "command", anyWords, false },
	{ "wait", 1, true },
	{ "screenshot", 1, false },
	{ "record", 1, false },
	{ "stop", 0, false },
	{ "quit", 0, false },
};

double DistanceTo(const DVec3& in_from, const DVec3& in_to)
{
	return std::hypot(in_to.x - in_from.x, in_to.z - in_from.z);
}
}

Error DevScript::Start(std::string_view in_path)
{
	const std::string path(in_path);
	filesystem::Buffer buffer;

	if (filesystem::ReadFile(path.c_str(), buffer) != Error::NONE)
	{
		return Error::FILESYSTEM_FAILURE;
	}

	std::istringstream text(std::string(reinterpret_cast<const char*>(buffer.data), buffer.bytes));
	std::string line;

	for (int lineNumber = 1; std::getline(text, line); ++lineNumber)
	{
		std::istringstream words(line.substr(0, line.find('#')));

		Command command;
		command.line = lineNumber;

		if (!(words >> command.name))
		{
			continue;
		}

		std::getline(words >> std::ws, command.text);
		words = std::istringstream(command.text);

		bool areNumbers = true;

		for (std::string word; words >> word;)
		{
			char* end = nullptr;
			const double number = std::strtod(word.c_str(), &end);

			areNumbers = areNumbers && *end == '\0' && std::isfinite(number);
			command.numbers.push_back(number);
			command.words.push_back(std::move(word));
		}

		const auto shape = std::find_if(std::begin(shapes), std::end(shapes), [&](const Shape& in_shape)
		{
			return in_shape.name == command.name;
		});

		if (shape == std::end(shapes) || (shape->words != anyWords && shape->words != command.words.size()) || (shape->isNumeric && areNumbers == false))
		{
			SOLAR_LOG_ERR(CORE, "Line {} of {} makes no sense: {}", lineNumber, path, line);
			return Error::INVALID_DATA;
		}

		commands.push_back(std::move(command));
	}

	commands.push_back({ .name = "quit" });

	isRunning = true;
	next = 0;
	frames = 0;

	return Error::NONE;
}

DevScript::Frame DevScript::Update(const State& in_state, DebugSettings& inout_settings)
{
	Frame frame;

	while (isRunning && Run(commands[next], in_state, inout_settings, frame))
	{
		++next;
		frames = 0;
	}

	++frames;

	if (recording.empty() == false)
	{
		frame.picture = text::Format("captures/{}/{}.png", recording, recordedFrames);
		++recordedFrames;
	}

	return frame;
}

void DevScript::Describe(std::string_view in_line)
{
	if (recording.empty() == false)
	{
		descriptions += text::Format("{} {}\n", recordedFrames - 1, in_line);
	}

	if (screenshot.empty() == false)
	{
		SOLAR_LOG_INFO(CORE, "Screenshot {}: {}", screenshot, in_line);
		screenshot.clear();
	}
}

bool DevScript::Run(const Command& in_command, const State& in_state, DebugSettings& inout_settings, Frame& inout_frame)
{
	const std::vector<double>& numbers = in_command.numbers;

	if (in_command.name == "teleport")
	{
		// Put back until there is something to stand on, as it falls while it waits. The server may take a while to do it
		const bool isThere = DistanceTo(in_state.position, { numbers[0], 0.0, numbers[2] }) < 0.01;

		if (frames < 4 || isThere == false || in_state.isTerrainLoaded == false)
		{
			destination.reset();
			inout_frame.teleport = DVec3{ numbers[0], numbers[1], numbers[2] };
			inout_frame.snapsCamera = true;

			// Counts from when it was let go
			frames = std::min(frames, 4);

			return false;
		}

		inout_frame.snapsCamera = true;

		return in_state.isOnGround || frames > framesToLand;
	}

	if (in_command.name == "walk" || in_command.name == "sprint")
	{
		const DVec3 target = { numbers[0], 0.0, numbers[1] };
		const double distance = DistanceTo(in_state.position, target);

		if (frames == 0 || distance < closest - 0.001)
		{
			closest = distance;
			closestFrame = frames;
		}

		const bool isThere = distance < closeEnough;
		const bool isStuck = frames - closestFrame > framesUntilStuck;

		if (isStuck)
		{
			SOLAR_LOG_WARN(CORE, "Line {}: got no closer than {:.2f} m to {:.2f}, {:.2f}", in_command.line, closest, target.x, target.z);
		}

		if (isThere || isStuck)
		{
			destination.reset();
			return true;
		}

		destination = target;
		isSprinting = in_command.name == "sprint";

		return false;
	}

	if (in_command.name == "hold")
	{
		heldRight = static_cast<float>(numbers[0]);
		heldForward = static_cast<float>(numbers[1]);
		return true;
	}

	if (in_command.name == "arrows" || in_command.name == "drag")
	{
		(in_command.name == "arrows" ? heldArrows : heldDrag) = Vec2(static_cast<float>(numbers[0]), static_cast<float>(numbers[1]));
		return true;
	}

	if (in_command.name == "jump")
	{
		isJumping = true;
		return true;
	}

	if (in_command.name == "camera")
	{
		inout_settings.follow.yawDegrees = static_cast<float>(numbers[0]);
		inout_settings.follow.pitchDegrees = static_cast<float>(numbers[1]);
		inout_settings.follow.extent = static_cast<float>(numbers[2]);
		inout_frame.snapsCamera = true;
		return true;
	}

	if (in_command.name == "turn")
	{
		inout_settings.follow.yawDegrees = static_cast<float>(numbers[0]);
		return true;
	}

	if (in_command.name == "orbit")
	{
		if (frames == 0)
		{
			startYaw = inout_settings.follow.yawDegrees;
		}

		const double share = std::min(static_cast<double>(frames + 1) / std::max(numbers[1] * framesPerSecond, 1.0), 1.0);

		inout_settings.follow.yawDegrees = static_cast<float>(startYaw + numbers[0] * share);
		inout_frame.snapsCamera = true;

		return share >= 1.0;
	}

	if (in_command.name == "set")
	{
		if (ReadDebugSettings(in_command.words[0] + " = " + in_command.words[1], inout_settings) == 0)
		{
			SOLAR_LOG_WARN(CORE, "Line {}: there is no setting {} that can be {}", in_command.line, in_command.words[0], in_command.words[1]);
		}

		return true;
	}

	if (in_command.name == "point")
	{
		pointer = Vec2(static_cast<float>(numbers[0]), static_cast<float>(numbers[1]));
		return true;
	}

	if (in_command.name == "click")
	{
		const bool isPrimary = in_command.words[0] == "left";
		inout_frame.actions.push_back(isPrimary ? player::ActionKind::PRIMARY : player::ActionKind::SECONDARY);
		return true;
	}

	if (in_command.name == "pick")
	{
		inout_frame.actions.push_back(player::ActionKind::PICK);
		return true;
	}

	if (in_command.name == "command")
	{
		inout_frame.typed.push_back(in_command.text);
		return true;
	}

	if (in_command.name == "wait")
	{
		return frames >= static_cast<int>(std::lround(numbers[0] * framesPerSecond));
	}

	if (in_command.name == "screenshot")
	{
		// Taken of the frame about to be drawn, so the next command waits for the one after
		if (frames == 0)
		{
			if (recording.empty() == false)
			{
				SOLAR_LOG_WARN(CORE, "Line {}: there is no screenshot of its own while recording, which has the frame already", in_command.line);
			}

			screenshot = in_command.words[0];
			inout_frame.picture = "captures/" + screenshot + ".png";
			return false;
		}

		return true;
	}

	if (in_command.name == "record")
	{
		StopRecording();
		recording = in_command.words[0];
		return true;
	}

	if (in_command.name == "stop")
	{
		StopRecording();
		return true;
	}

	StopRecording();
	isRunning = false;
	isFinished = true;

	return true;
}

void DevScript::StopRecording()
{
	if (recording.empty() == false)
	{
		(void)filesystem::WriteFile(("captures/" + recording + ".txt").c_str(), descriptions.data(), descriptions.size());
	}

	recording.clear();
	descriptions.clear();
	recordedFrames = 0;
}

player::Input DevScript::GetInput(const DVec3& in_position)
{
	player::Input input;
	input.forward = heldForward;
	input.right = heldRight;
	input.jump = isJumping;
	isJumping = false;

	if (destination)
	{
		const double distance = DistanceTo(in_position, *destination);

		input.forwardYaw = static_cast<float>(std::atan2(destination->x - in_position.x, -(destination->z - in_position.z)));
		input.forward = static_cast<float>(std::min(distance / walkPerTick, 1.0));
		input.right = 0.0f;
		input.sprint = isSprinting && distance > 2.0 * walkPerTick;
	}

	return input;
}

player::WalkKeys DevScript::GetWalkKeys()
{
	const auto toWay = [](float in_held)
	{
		return in_held > 0.0f ? 1 : (in_held < 0.0f ? -1 : 0);
	};

	const auto toKey = [](int in_now, int in_before, int in_way)
	{
		return player::WalkKey{ .presses = in_now == in_way && in_before != in_way ? 1 : 0, .isHeld = in_now == in_way };
	};

	const IVec2 before = keysBefore;
	const IVec2 now = IsWalking() ? IVec2(0, 0) : IVec2(toWay(heldRight), toWay(heldForward));
	keysBefore = now;

	return {
		.forward = toKey(now.y, before.y, 1),
		.back = toKey(now.y, before.y, -1),
		.right = toKey(now.x, before.x, 1),
		.left = toKey(now.x, before.x, -1),
	};
}
}
