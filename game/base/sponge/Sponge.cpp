#include "solar/Module.hpp"
#include "solar/player/Player.hpp"
#include "solar/world/World.hpp"

#include <cmath>
#include <numbers>

using namespace solar;

namespace
{
	// Radians per tick, so about 90 degrees a second at 60 ticks
	constexpr float spinPerTick = std::numbers::pi_v<float> / 2.0f / 60.0f;
	float spin = 0.0f;

	world::Entity halo;
}

void OnInit()
{
	halo = world::Spawn();
	world::SetModel(halo, "base:menger");
}

void OnTick()
{
	// Changes when the player respawns or base/player is rebuilt, so ask again every tick
	const world::Entity player = player::GetControlled();

	if (world::IsAlive(player) == false)
	{
		world::SetModel(halo, "");
		return;
	}

	static bool isAttached = false;

	world::Transform transform;

	spin = std::fmod(spin + spinPerTick, 2.0f * std::numbers::pi_v<float>);

	if (isAttached)
	{
		transform.position = world::GetTransform(player).position;
		transform.position.y += 2.2;
		transform.scale = 0.3f;
	}
	else
	{
		transform.position = { 1, 0.5, 5 };
	}

	transform.rotation = Quat::FromYaw(spin);

	DVec3 playerPosition = world::GetTransform(player).position;

	double distanceToPlayer = sqrt(
		((playerPosition.x - transform.position.x) * (playerPosition.x - transform.position.x)) +
		((playerPosition.y - transform.position.y) * (playerPosition.y - transform.position.y)) +
		((playerPosition.z - transform.position.z) * (playerPosition.z - transform.position.z))
	);

	if (distanceToPlayer < 0.8f)
	{
		isAttached = true;
	}

	world::SetModel(halo, "base:menger");
	world::SetTransform(halo, transform);
}
