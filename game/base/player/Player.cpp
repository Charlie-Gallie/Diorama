#include "solar/Module.hpp"
#include "solar/core/Log.hpp"
#include "solar/player/Player.hpp"
#include "solar/world/World.hpp"

#include <cmath>
#include <numbers>

using namespace solar;

namespace
{
	constexpr float pi = std::numbers::pi_v<float>;

	// How the player moves. The engine keeps the speed it is going and resolves the collisions, and
	// this decides what it is asked to do
	constexpr world::CharacterSettings settings = {
		.halfWidth = 0.225f,
		.height = 1.8f,
		.walkSpeed = 4.5f,
		.sprintSpeed = 8.0f,
		.jumpHeight = 1.15f,
	};

	// Beside the props at the origin rather than on top of them
	constexpr double spawnX = -3.0;
	constexpr double spawnZ = 3.0;

	// Below this it has fallen out of the world, off the edge of what has been generated
	constexpr double fallLimit = -80.0;

	// Radians per second it turns towards where it is going, and the speed below which it keeps the way
	// it was facing, so it does not spin round when it stops
	constexpr float turnSpeed = 30.0f;
	constexpr double turnMinimumSpeed = 0.5;

	// The outline model is one voxel bigger than a block all round, so it sits outside the faces
	constexpr double blockMetres = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;
	constexpr double outlineOverhang = 0.025;

	// Kept in the module, so lost on reload. Both are found again in OnInit, the player through
	// player::GetControlled and the outline by spawning a new one
	world::Entity character;
	world::Entity outline;
	float facing = 0.0f;

	// Whether it has been stood on the ground yet. Until the terrain is generated there is nothing to
	// stand on, so it waits rather than falling
	bool isPlaced = false;

	void Spawn(world::Transform in_where)
	{
		character = world::Spawn();
		world::SetModel(character, "base:character");
		world::Teleport(character, in_where);
		player::SetControlled(character);

		facing = in_where.rotation.GetYaw();
	}

	// On the ground at the spawn point, or nowhere yet if the terrain is not there
	bool Respawn()
	{
		const world::GroundHit ground = world::FindGround(spawnX, spawnZ, 60.0, -60.0);

		if (ground.found == false)
		{
			return false;
		}

		facing = 0.0f;
		world::Teleport(character, { .position = { spawnX, ground.height, spawnZ }, .rotation = {} });

		return true;
	}

	void Turn(const world::CharacterState& in_state)
	{
		if (std::hypot(in_state.velocity.x, in_state.velocity.z) < turnMinimumSpeed)
		{
			return;
		}

		// A positive yaw turns the model's front, +z, towards (sin yaw, cos yaw)
		const float target = static_cast<float>(std::atan2(in_state.velocity.x, in_state.velocity.z));

		// The short way round, as an angle between -pi and pi
		const float difference = std::remainder(target - facing, 2.0f * pi);
		const float maxTurn = turnSpeed * static_cast<float>(world::tickSeconds);

		facing += std::fabs(difference) <= maxTurn ? difference : std::copysign(maxTurn, difference);
		facing = std::remainder(facing, 2.0f * pi);
	}

	// Outlines the block under the cursor, or hides the outline when the cursor is not over one
	void UpdateOutline(const player::Input& in_input)
	{
		if (in_input.cursorOnBlock == false)
		{
			world::SetModel(outline, "");
			return;
		}

		// A point on a face belongs to both blocks either side of it, so step back into the one hit
		const DVec3 inside = in_input.cursorPoint - in_input.cursorNormal * 0.01;
		const double x = std::floor(inside.x / blockMetres);
		const double y = std::floor(inside.y / blockMetres);
		const double z = std::floor(inside.z / blockMetres);

		world::Transform transform;
		transform.position = { (x + 0.5) * blockMetres, y * blockMetres - outlineOverhang, (z + 0.5) * blockMetres };

		world::SetModel(outline, "base:block_outline");
		world::Teleport(outline, transform);
	}
}

void OnInit()
{
	// A rebuild of this module takes over the player where the last build left it, so editing this
	// file does not send it back to the start. The old build's entities go once this one has started
	const world::Entity previous = player::GetControlled();

	if (world::IsAlive(previous))
	{
		Spawn(world::GetTransform(previous));
		isPlaced = true;
	}
	else
	{
		Spawn({ .position = { spawnX, 0.0, spawnZ }, .rotation = {} });
	}

	outline = world::Spawn();

	SOLAR_LOG_INFO(MODULES, "The player is ready");
}

void OnTick()
{
	const player::Input input = player::GetInput();

	if (isPlaced == false || world::GetTransform(character).position.y < fallLimit)
	{
		isPlaced = Respawn();
	}

	UpdateOutline(input);

	if (isPlaced == false)
	{
		return;
	}

	// Forward is wherever the camera faces, flattened onto the ground, and right is a quarter turn
	// clockwise from it seen from above
	const float forwardX = std::sin(input.viewYaw);
	const float forwardZ = -std::cos(input.viewYaw);

	const world::CharacterMove move = {
		.x = forwardX * input.forward - forwardZ * input.right,
		.z = forwardZ * input.forward + forwardX * input.right,
		.jump = input.jump,
		.sprint = input.sprint,
	};

	const world::CharacterState state = world::MoveCharacter(character, move, settings);

	Turn(state);

	world::Transform transform = world::GetTransform(character);
	transform.rotation = Quat::FromYaw(facing);
	world::SetTransform(character, transform);
}
