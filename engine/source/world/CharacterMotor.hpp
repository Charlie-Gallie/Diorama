#pragma once

#include "solar/core/DVec3.hpp"

namespace solar::world
{
	class Terrain;

	// What a character wants to do for one tick. The direction is in the world, horizontal, and no
	// longer than one, so whoever builds the command decides what "forward" means
	struct CharacterCommand
	{
		double moveX = 0.0;
		double moveZ = 0.0;
		bool jump = false;
		bool sprint = false;
	};

	struct CharacterState
	{
		// The centre of the base of its box, like an entity's position
		DVec3 position;
		DVec3 velocity;
		bool onGround = false;
	};

	// The box a character collides as. Narrower than a block, so a one block gap can be walked through
	struct CharacterShape
	{
		double halfWidth = 0.225;
		double height = 1.8;
	};

	// Moves a character through the terrain by one tick: walking, gravity, jumping, and stepping up
	// onto a ledge one block high without jumping. Collision is against whole blocks, not voxels, so
	// the surface relief inside a block never catches a foot.
	//
	// Kinematic rather than simulated: the character is never pushed by anything, and moves exactly
	// where its command and the blocks let it. Pushing and being pushed arrive with physics
	void StepCharacter(const Terrain& in_terrain, const CharacterShape& in_shape, const CharacterCommand& in_command, double in_deltaTime, CharacterState& inout_state);

	// Whether the box at this position overlaps a solid block
	bool CharacterOverlaps(const Terrain& in_terrain, const CharacterShape& in_shape, const DVec3& in_position);

	// The height of the highest solid block top in the column under a point, searching down from
	// in_fromY to in_toY. False if there is none
	bool FindGround(const Terrain& in_terrain, double in_x, double in_z, double in_fromY, double in_toY, double& out_height);
}
