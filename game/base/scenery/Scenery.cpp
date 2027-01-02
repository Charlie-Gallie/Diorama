#include <array>
#include <numbers>
#include <string_view>

#include "solar/Module.hpp"
#include "solar/world/World.hpp"

using namespace solar;

// The things that stand about in the places that worldgen builds.
// Spawned by this module as a generator can only make chunks, and gone with it when it is rebuilt.
namespace
{
struct Prop
{
	std::string_view model;

	// In meters, with the middle of its base.
	DVec3 position;
	float yawDegrees = 0.0f;
};

// Around the garage, whose walls are in worldgen/Garage.cpp.
constexpr std::array GARAGE = {
	// One being worked on between the posts of the lift, one parked outside, and one that nobody came back for.
	Prop{ "base:car_red", { 0.3, 0.0, -7.9 }, 90.0f },
	Prop{ "base:car_green", { 8.3, 0.0, 0.1 }, 118.0f },
	Prop{ "base:car_wreck", { -10.4, 0.0, -4.0 }, 24.0f },

	// Over the doors, standing on the edge of the roof.
	Prop{ "base:sign_garage", { -1.6, 3.15, -4.1 }, 0.0f },

	// In the workshop.
	Prop{ "base:tool_cabinet", { -1.9, 0.0, -10.6 }, 14.0f },
	Prop{ "base:engine", { -3.5, 0.0, -9.0 }, 62.0f },
	Prop{ "base:floor_jack", { -2.3, 0.0, -7.0 }, 205.0f },
	Prop{ "base:tire_stack", { -4.9, 0.0, -7.3 }, 0.0f },
	Prop{ "base:drum_blue", { 1.9, 0.0, -10.5 }, 40.0f },
	Prop{ "base:bucket", { -3.6, 0.0, -6.2 }, 0.0f },
	Prop{ "base:fuel_can", { 1.35, 0.0, -10.2 }, 70.0f },
	Prop{ "base:tire", { -4.4, 0.0, -5.6 }, 0.0f },

	// In the office and the store.
	Prop{ "base:chair", { 4.9, 0.0, -5.7 }, 200.0f },
	Prop{ "base:sofa", { 3.68, 0.0, -7.3 }, 0.0f },
	Prop{ "base:tire_stack", { 3.4, 0.0, -8.9 }, 30.0f },

	// Against the front and about the yard.
	Prop{ "base:wheel_leaning", { -1.75, 0.0, -4.05 }, 0.0f },
	Prop{ "base:tire_stack", { -5.1, 0.0, -3.7 }, 50.0f },
	Prop{ "base:car_door", { 2.0, 0.0, -4.0 }, 0.0f },
	Prop{ "base:drum_rusty", { 6.4, 0.0, -3.9 }, 0.0f },
	Prop{ "base:drum_blue", { 7.1, 0.0, -4.3 }, 130.0f },
	Prop{ "base:car_hood", { 6.35, 0.0, -5.6 }, 90.0f },
	Prop{ "base:tire", { -7.0, 0.0, -2.2 }, 0.0f },
	Prop{ "base:tire", { -6.3, 0.0, -2.9 }, 60.0f },
	Prop{ "base:drum_rusty", { -8.6, 0.0, -8.3 }, 75.0f },
	Prop{ "base:fuel_can", { 5.8, 0.0, -3.7 }, 25.0f },
};
}

void OnInit()
{
	for (const Prop& prop : GARAGE)
	{
		const world::Entity entity = world::Spawn();
		const float yaw = prop.yawDegrees * std::numbers::pi_v<float> / 180.0f;

		world::SetModel(entity, prop.model);
		world::Teleport(entity, { .position = prop.position, .rotation = Quat::FromYaw(yaw) });
	}
}
