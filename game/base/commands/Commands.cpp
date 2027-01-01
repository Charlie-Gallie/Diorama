#include "solar/commands/Commands.hpp"
#include "solar/Module.hpp"
#include "solar/player/Player.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

using namespace solar;

namespace
{
	// What can be put in the world. Nothing can be asked what models there are yet
	constexpr std::array<std::string_view, 2> models = { "base:menger", "base:character" };

	constexpr std::string_view package = "base:";

	// How far in front of them something goes when the cursor is not over the ground, in metres
	constexpr double spawnDistance = 2.0;

	void Teleport(commands::Caller in_caller, commands::Position in_place)
	{
		if (world::IsAlive(in_caller.character) == false)
		{
			commands::Refuse("You have no character to move");
			return;
		}

		world::Transform transform = world::GetTransform(in_caller.character);
		transform.position = in_place;
		world::Teleport(in_caller.character, transform);

		commands::Reply("Moved to {:.2f} {:.2f} {:.2f}", in_place.x, in_place.y, in_place.z);
	}

	void Where(commands::Caller in_caller)
	{
		if (world::IsAlive(in_caller.character) == false)
		{
			commands::Refuse("You have no character, so you are nowhere");
			return;
		}

		const DVec3 position = world::GetTransform(in_caller.character).position;
		commands::Reply("You are at {:.2f} {:.2f} {:.2f}", position.x, position.y, position.z);
	}

	void Spawn(commands::Caller in_caller, std::string_view in_model)
	{
		// The package can be left out, as it can for a command
		const auto model = std::find_if(models.begin(), models.end(), [&](std::string_view in_known)
		{
			return in_known == in_model || in_known.substr(package.size()) == in_model;
		});

		if (model == models.end())
		{
			commands::Refuse("There is no model called {}. There is {} and {}", in_model, models[0], models[1]);
			return;
		}

		const player::Input input = player::GetInput();
		world::Transform transform;

		if (input.cursorOnBlock)
		{
			transform.position = input.cursorPoint;
		}
		else if (world::IsAlive(in_caller.character))
		{
			transform = world::GetTransform(in_caller.character);
			const double facing = transform.rotation.GetYaw();
			transform.position.x += std::sin(facing) * spawnDistance;
			transform.position.z += std::cos(facing) * spawnDistance;
		}
		else
		{
			commands::Refuse("Nobody is pointing anywhere, so there is nowhere to put it");
			return;
		}

		const world::Entity entity = world::Spawn();

		if (world::IsAlive(entity) == false)
		{
			commands::Refuse("There is no room for any more");
			return;
		}

		world::Teleport(entity, transform);
		world::SetModel(entity, *model);

		commands::Reply("Put {} at {:.2f} {:.2f} {:.2f}", *model, transform.position.x, transform.position.y, transform.position.z);
	}
}

void OnInit()
{
	commands::Add("teleport", Teleport, { .help = "Moves you somewhere at once. ~ is where you are, as in ~ ~10 ~", .parameters = "x y z" });
	commands::Add("where", Where, { .help = "Says where you are", .access = commands::Access::EVERYONE });
	commands::Add("spawn", Spawn, { .help = "Puts something where your cursor is, or in front of you", .parameters = "model" });
}
