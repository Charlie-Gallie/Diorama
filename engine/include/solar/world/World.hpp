#pragma once

// The world, as game code and modules see it. Every function here is in the module API, so a module
// calls exactly what engine code calls.
//
// Entities:
//
// Changes to what exists are queued to the end of the tick: an entity Spawn returns can be set up at
// once, but other code first sees it on the next tick, and one that is destroyed stays alive until the
// tick ends. Writes to an entity's values take effect immediately. Using an entity that no longer
// exists does nothing and reads give defaults, since another mod destroying yours is normal - check
// IsAlive where it matters

#include "solar/core/DVec3.hpp"
#include "solar/core/Quat.hpp"
#include "solar/world/Block.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace solar::world
{
// A handle to an entity, never a pointer, so it stays safe to hold after the entity has gone.
// It is the slot the entity lives in plus how many times that slot has been reused, so a handle
// to something destroyed never reaches whatever takes its place. The default is no entity
struct Entity
{
	uint64_t value = 0;

	bool IsValid() const
	{
		return value != 0;
	}
	bool operator==(const Entity&) const = default;
};

// Where an entity is, which way it faces and how big it is. The position is the centre of the
// model's base, since things stand on the ground. Scale is uniform only, because a voxel stretched
// on one axis is no longer a cube
struct Transform
{
	DVec3 position;
	Quat rotation;
	float scale = 1.0f;

	bool operator==(const Transform&) const = default;
};

// Creates an entity with no model at the origin. Returns an invalid entity if the caller has
// spawned too many this tick
Entity Spawn();

// Takes effect at the end of the tick
void Destroy(Entity in_entity);

bool IsAlive(Entity in_entity);

// The engine draws an entity between its last two ticks, so a move here is shown smoothly. A
// transform holding NaN or infinity is ignored, and a module passing one is stopped before it gets here
void SetTransform(Entity in_entity, const Transform& in_transform);
Transform GetTransform(Entity in_entity);

// Moves an entity without drawing the journey, for anything that should jump rather than slide
void Teleport(Entity in_entity, const Transform& in_transform);

// Models are found by name, such as "base:menger". A name nothing has loaded draws nothing, and an
// empty name takes the model away
void SetModel(Entity in_entity, std::string_view in_name);

// --- Characters ---

// How long one tick is. Everything that moves per tick moves by this much time
inline constexpr double tickSeconds = 1.0 / 60.0;

// The box a character collides as and how it moves. The box is narrower than a block by default, so
// a one block gap can be walked through. Values outside what makes sense are clamped
struct CharacterSettings
{
	float halfWidth = 0.225f;
	float height = 1.8f;

	// Metres per second
	float walkSpeed = 4.5f;
	float sprintSpeed = 7.5f;

	// High enough to clear two blocks, since one is climbed by stepping
	float jumpHeight = 1.15f;

	// How quickly it speeds up, and slows down or turns, on the ground and in the air, in metres per second each second.
	// These decide how far a tap of a key goes, which should be about a block
	float acceleration = 30.0f;
	float deceleration = 45.0f;
	float airAcceleration = 12.0f;

	// A jump asked for this long after walking off an edge, or this long before landing, still counts, in seconds. People
	// press a little early or late and never know that they did
	float lateJump = 0.1f;
	float earlyJump = 0.12f;

	// Walking straight into something that only catches this much of its width slides it round the corner, in metres
	float cornerSlip = 0.15f;
};

// What a character is asked to do for one tick. The direction is horizontal in the world, and one
// longer than one is shortened to one, so whoever builds it decides what "forward" means
struct CharacterMove
{
	float x = 0.0f;
	float z = 0.0f;
	bool jump = false;
	bool sprint = false;
};

struct CharacterState
{
	DVec3 velocity;
	bool onGround = false;

	// From a jump until it lands
	bool isJumping = false;

	// Seconds since it last stood on something, and since a jump was last asked for
	float airTime = 0.0f;
	float sinceJumpWanted = 1000.0f;

	// The wall it walked into this tick, as the way the wall faces along each axis, or zero. Both in a corner
	float wallX = 0.0f;
	float wallZ = 0.0f;
};

// Moves an entity as a character for one tick: walking, gravity, jumping, and stepping up or down a
// ledge one block high without jumping or falling, which is drawn as a glide. It collides with whole blocks rather than
// voxels, so the relief inside a block never catches a foot, and with nothing else yet.
//
// Kinematic rather than simulated, so it goes exactly where the move and the blocks let it. The
// engine keeps its velocity between ticks, so a module reloading does not stop it mid jump, and a
// Teleport stops it. Sets the entity's position and leaves its rotation alone
CharacterState MoveCharacter(Entity in_entity, const CharacterMove& in_move, const CharacterSettings& in_settings);

// --- Terrain ---

// How far up and down anything is looked for, in metres
inline constexpr double furthestHeight = 10000.0;

struct GroundHit
{
	double height = 0.0;
	bool found = false;
};

// The top of whatever block is solid under a point, searching down from
// in_fromY to in_toY. Neither counts for more than furthestHeight, and nothing is found where no terrain
// is loaded
GroundHit FindGround(double in_x, double in_z, double in_fromY, double in_toY);

// The number a block type has for this session, such as "base:stone". Numbers are handed out at
// runtime, so look one up once rather than keeping it anywhere that outlives the session. A name
// nothing has registered gives air and is reported.
//
// A variation is "base:wood[type=walnut,style=log,wear=worn]". What is left out is as the block has it.
BlockType FindBlockType(std::string_view in_name);

// Replaces a whole chunk with in_blocks, which holds chunkBlockCount entries laid out as
// ChunkBlockIndex says. The usual answer to OnGenerateChunk. Any other count is reported and ignored,
// and a block that does not exist is reported and becomes air
void SetChunk(const ChunkCoord& in_coord, std::span<const BlockEntry> in_blocks);

// The block at a position. Air if no terrain is loaded there.
BlockEntry GetBlock(const BlockPosition& in_position);

// Changes one block, which air removes.
// Every player sees it, and the chunk is kept as it is from then on rather than generated again.
// Returns false if no terrain is loaded there, or if there is no such block.
bool SetBlock(const BlockPosition& in_position, BlockEntry in_block);

// What the world is generated from. A generator that takes everything from this and the chunk
// makes the same world every time
uint64_t GetSeed();
}
