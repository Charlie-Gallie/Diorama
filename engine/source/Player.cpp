#include "Player.hpp"

#include "solar/core/Log.hpp"
#include "world/EntityStore.hpp"
#include "world/Terrain.hpp"

#include <cmath>
#include <numbers>

namespace solar
{
	namespace
	{
		// Beside the props at the origin rather than on top of them
		constexpr double spawnX = -3.0;
		constexpr double spawnZ = 3.0;

		// How far up and down the spawn column is searched for ground
		constexpr double spawnSearchTop = 60.0;
		constexpr double spawnSearchBottom = -60.0;

		// Below this it has fallen out of the world, off the edge of what has been generated
		constexpr double fallLimit = -80.0;

		// Radians per second it turns towards where it is going
		constexpr float turnSpeed = 12.0f;

		// Moving slower than this keeps the way it was facing, so it does not spin when stopping
		constexpr double turnMinimumSpeed = 0.5;
	}

	void Player::Spawn(world::EntityStore& inout_entities, const world::Terrain& in_terrain)
	{
		double ground = 0.0;

		// No ground yet, most likely because the terrain has not been generated
		if (world::FindGround(in_terrain, spawnX, spawnZ, spawnSearchTop, spawnSearchBottom, ground) == false)
		{
			return;
		}

		state = {};
		state.position = { spawnX, ground, spawnZ };
		previousPosition = state.position;

		if (entity.IsValid() == false)
		{
			entity = inout_entities.Spawn(world::engineOwner);
			inout_entities.SetModel(entity, inout_entities.FindOrAddModel("base:figure"));
		}

		inout_entities.Teleport(entity, { .position = state.position, .rotation = Quat::FromYaw(facing) });

		SOLAR_LOG_INFO(WORLD, "Player spawned at ({:.1f}, {:.1f}, {:.1f})", state.position.x, state.position.y, state.position.z);
	}

	void Player::Tick(world::EntityStore& inout_entities, const world::Terrain& in_terrain, const world::CharacterCommand& in_command, double in_deltaTime)
	{
		if (entity.IsValid() == false || state.position.y < fallLimit)
		{
			Spawn(inout_entities, in_terrain);

			if (entity.IsValid() == false)
			{
				return;
			}
		}

		previousPosition = state.position;

		world::StepCharacter(in_terrain, shape, in_command, in_deltaTime, state);

		// A positive yaw turns +x towards -z, so the model's +z faces along (sin yaw, cos yaw)
		if (std::hypot(state.velocity.x, state.velocity.z) > turnMinimumSpeed)
		{
			const float target = static_cast<float>(std::atan2(state.velocity.x, state.velocity.z));

			// The short way round, as an angle between -pi and pi
			const float pi = std::numbers::pi_v<float>;
			const float difference = std::remainder(target - facing, 2.0f * pi);
			const float maxTurn = turnSpeed * static_cast<float>(in_deltaTime);

			facing += std::fabs(difference) <= maxTurn ? difference : std::copysign(maxTurn, difference);
			facing = std::remainder(facing, 2.0f * pi);
		}

		inout_entities.SetTransform(entity, { .position = state.position, .rotation = Quat::FromYaw(facing) });
	}
}
