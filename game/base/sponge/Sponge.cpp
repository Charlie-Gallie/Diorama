#include "solar/Module.hpp"
#include "solar/core/Log.hpp"
#include "solar/world/World.hpp"

#include <numbers>

using namespace solar;

namespace
{
	constexpr float degrees = std::numbers::pi_v<float> / 180.0f;

	// Slow enough that a stepped turn would be easy to tell from a smooth one, which is what this is here
	// to show. The engine draws between ticks, so it turns smoothly at any frame rate
	constexpr float turnPerTick = 500.0f * degrees / 60.0f;

	// Lives in the module's memory, so it is lost on reload. That is fine here, because a reload destroys
	// the old build's sponge and OnInit spawns a new one
	world::Entity sponge;
}

void OnInit()
{
	sponge = world::Spawn();

	// Beside the full-size sponge, turned and halved, because a cube is the one shape where both are
	// obvious at a glance
	world::SetTransform(sponge, {
		.position = { -2, 2.0, 6.0 },
		.rotation = Quat::FromYaw(25.0f * degrees),
		.scale = 0.5f,
	});

	world::SetModel(sponge, "base:menger");

	SOLAR_LOG_INFO(MODULES, "Spawned the sponge");
}

void OnTick()
{
	world::Transform transform = world::GetTransform(sponge);
	transform.rotation = Quat::FromYaw(turnPerTick) * transform.rotation;
	world::SetTransform(sponge, transform);
}
