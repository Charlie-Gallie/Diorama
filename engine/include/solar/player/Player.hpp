#pragma once

// The local player, as game code and modules see it. Every function here is in the module API.
//
// There is one player until there is a server for others to join. Then input arrives per player and
// tick from the network, and these grow a player to ask about

#include <cstdint>

#include "solar/core/DVec3.hpp"
#include "solar/world/Block.hpp"
#include "solar/world/World.hpp"

namespace solar::player
{
// What the player asked for this tick
struct Input
{
	// How much of full speed to walk forward and to the right with, each between -1 and 1
	float forward = 0.0f;
	float right = 0.0f;

	// Jump was pressed since the last tick or is held, so a tap between two ticks is not lost
	bool jump = false;
	bool sprint = false;

	// Which way forward is about the vertical, in radians, along (sin yaw, -cos yaw) in x and z. The engine has already
	// worked the walk keys and the camera into it, so with those it is the way to walk and right is 0
	float forwardYaw = 0.0f;

	// The block face under the cursor, if the cursor is over the terrain. The point is where the
	// cursor's ray met it and the normal is the face, a unit step along one axis
	bool cursorOnBlock = false;
	DVec3 cursorPoint;
	DVec3 cursorNormal;

	// The entity under the cursor, unless terrain is in front of it.
	// Never the character of the player.
	world::Entity cursorEntity;
};

Input GetInput();

enum class ActionKind : uint8_t
{
	// A left click.
	PRIMARY,

	// A right click.
	SECONDARY,

	// Asks to hold the same kind of block as the one under the cursor.
	PICK,

	COUNT_
};

// Something the player did once, rather than something held down.
struct Action
{
	ActionKind kind = ActionKind::PRIMARY;

	// Whether the cursor was over a block. The positions mean nothing otherwise.
	bool isOnBlock = false;
	world::BlockPosition block;

	// The position against the face under the cursor, where a block placed on that face belongs.
	world::BlockPosition beside;
};

// What the player has done since the last tick, oldest first.
// Every module sees all of it. An index outside the count gives an action that is not on a block.
// A client can claim anything, so check what matters, such as how far away the block is.
int32_t GetActionCount();
Action GetAction(int32_t in_index);

// The block the player holds, which is shown on their screen. Air is nothing.
// A block that does not exist is ignored.
void SetHeldBlock(world::BlockEntry in_block);
world::BlockEntry GetHeldBlock();

// The entity the player controls. The camera follows it, and whoever takes over from a module that
// reloaded can find it again here
void SetControlled(world::Entity in_entity);
world::Entity GetControlled();
}
