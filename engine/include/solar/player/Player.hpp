#pragma once

// The local player, as game code and modules see it. Every function here is in the module API.
//
// There is one player until there is a server for others to join. Then input arrives per player and
// tick from the network, and these grow a player to ask about

#include "solar/core/DVec3.hpp"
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

	// The entity the player controls. The camera follows it, and whoever takes over from a module that
	// reloaded can find it again here
	void SetControlled(world::Entity in_entity);
	world::Entity GetControlled();
}
