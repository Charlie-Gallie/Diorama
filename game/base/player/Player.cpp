#include "Building.hpp"
#include "solar/Module.hpp"
#include "solar/core/Spring.hpp"
#include "solar/player/Player.hpp"
#include "solar/world/World.hpp"

#include <cmath>
#include <numbers>

using namespace solar;

namespace
{
constexpr float pi = std::numbers::pi_v<float>;

// How the player moves. The engine keeps the speed it is going and resolves the collisions, and
// this decides what it is asked to do.
//
// A quick tap of a key goes about one block, which is what makes it possible to line up a jump. That is up to how fast it
// speeds up and slows down more than to how fast it walks.
//
// Catching a door frame with up to two thirds of its width slides it through, as nobody can line up with a door exactly
constexpr world::CharacterSettings settings = {
	.halfWidth = 0.225f,
	.height = 1.8f,
	.walkSpeed = 4.5f,
	.sprintSpeed = 8.0f,
	.jumpHeight = 1.15f,
	.acceleration = 30.0f,
	.deceleration = 45.0f,
	.airAcceleration = 12.0f,
	.lateJump = 0.1f,
	.earlyJump = 0.12f,
	.cornerSlip = 0.3f,
};

// Beside the props at the origin rather than on top of them
constexpr double spawnX = -3.0;
constexpr double spawnZ = 3.0;

// Below this it has fallen out of the world. Far down, as the ground has no bottom and somebody may dig.
constexpr double fallLimit = -1000.0;

// How quickly it turns to face where it is going, per second. It is most of the way there in a quarter of a second, starting
// and stopping gently
constexpr float turnRate = 15.0f;

// Slower than this against a wall, in metres per second, is pushing against it rather than sliding along
constexpr double pushingSpeed = 0.5;

// Kept in the module, so lost on reload. It is found again in OnInit through player::GetControlled
world::Entity character;
float facing = 0.0f;
float wantedFacing = 0.0f;
float facingSpeed = 0.0f;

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
	wantedFacing = facing;
	facingSpeed = 0.0f;
}

// Takes it to the spawn point to wait there, as the terrain is only loaded around the player.
void ReturnToSpawn()
{
	facing = 0.0f;
	wantedFacing = 0.0f;
	facingSpeed = 0.0f;
	world::Teleport(character, { .position = { spawnX, 0.0, spawnZ }, .rotation = {} });
	isPlaced = false;
}

// Stands it on the ground at the spawn point. False if there is none yet, as the terrain is still on its way.
bool TryPlace()
{
	const world::GroundHit ground = world::FindGround(spawnX, spawnZ, 60.0, -60.0);

	if (ground.found == false)
	{
		return false;
	}

	world::Teleport(character, { .position = { spawnX, ground.height, spawnZ }, .rotation = {} });

	return true;
}

void Turn(const world::CharacterMove& in_move, const world::CharacterState& in_state)
{
	double x = in_move.x;
	double z = in_move.z;

	// Goes by what was asked for, so it turns at once, and stays the way it was once nothing is. Against a wall it looks
	// where it slides, or squarely at the wall if it goes nowhere
	if (in_state.wallX != 0.0f || in_state.wallZ != 0.0f)
	{
		if (std::hypot(in_state.velocity.x, in_state.velocity.z) >= pushingSpeed)
		{
			x = in_state.velocity.x;
			z = in_state.velocity.z;
		}
		else if ((x != 0.0 || z != 0.0) && (in_state.wallX == 0.0f || in_state.wallZ == 0.0f))
		{
			x = -in_state.wallX;
			z = -in_state.wallZ;
		}
	}

	// A positive yaw turns the model's front, +z, towards (sin yaw, cos yaw)
	if (x != 0.0 || z != 0.0)
	{
		wantedFacing = static_cast<float>(std::atan2(x, z));
	}

	// The short way round, as an angle between -pi and pi
	wantedFacing = facing + std::remainder(wantedFacing - facing, 2.0f * pi);
	StepSpring(facing, facingSpeed, wantedFacing, turnRate, static_cast<float>(world::tickSeconds));

	const float turns = std::round(facing / (2.0f * pi)) * 2.0f * pi;
	facing -= turns;
	wantedFacing -= turns;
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

	building::Initialize();
}

void OnTick()
{
	const player::Input input = player::GetInput();

	// Another module or a command may have destroyed the character.
	if (world::IsAlive(character) == false)
	{
		Spawn({ .position = { spawnX, 0.0, spawnZ }, .rotation = {} });
		isPlaced = false;
	}

	if (world::GetTransform(character).position.y < fallLimit)
	{
		ReturnToSpawn();
	}

	if (isPlaced == false)
	{
		isPlaced = TryPlace();
	}

	building::Update(character, settings);

	if (isPlaced == false)
	{
		return;
	}

	// Right is a quarter turn clockwise from forward, seen from above
	const float forwardX = std::sin(input.forwardYaw);
	const float forwardZ = -std::cos(input.forwardYaw);

	const world::CharacterMove move = {
		.x = forwardX * input.forward - forwardZ * input.right,
		.z = forwardZ * input.forward + forwardX * input.right,
		.jump = input.jump,
		.sprint = input.sprint,
	};

	const world::CharacterState state = world::MoveCharacter(character, move, settings);

	Turn(move, state);

	world::Transform transform = world::GetTransform(character);
	transform.rotation = Quat::FromYaw(facing);
	world::SetTransform(character, transform);
}
