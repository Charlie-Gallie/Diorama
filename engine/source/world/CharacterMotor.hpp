#pragma once

#include "solar/core/DVec3.hpp"
#include "solar/world/Block.hpp"
#include "solar/world/World.hpp"

#include <cstdint>
#include <functional>

namespace solar::world
{
	class Terrain;

	// Moves a character through the terrain by one tick, as MoveCharacter describes. The position is the
	// centre of the base of its box, like an entity's. Returns how far it stepped up, or down if
	// negative, in metres
	double StepCharacter(const Terrain& in_terrain, const CharacterSettings& in_settings, const CharacterMove& in_move, double in_deltaTime, DVec3& inout_position, CharacterState& inout_state);

	// Whether the box at this position overlaps a solid block
	bool CharacterOverlaps(const Terrain& in_terrain, const CharacterSettings& in_settings, const DVec3& in_position);

	// The height of the highest solid block top in the column under a point, searching down from
	// in_fromY to in_toY. False if there is none
	bool FindGround(const Terrain& in_terrain, double in_x, double in_z, double in_fromY, double in_toY, double& out_height);

	struct BlockHit
	{
		// The block the ray reached, in whole blocks
		int64_t block[3] = { 0, 0, 0 };

		// The face it entered through, as a unit step along one axis
		int normal[3] = { 0, 0, 0 };

		// Where it entered, in metres
		DVec3 point;
		double distance = 0.0;
	};

	// The first block along a ray that is not air, solid or not, walked a block at a time. in_direction need not be normalised.
	// Blocks in_isIgnored returns true for are passed through, if it is given
	bool RaycastBlocks(
		const Terrain& in_terrain,
		const DVec3& in_origin,
		const DVec3& in_direction,
		double in_maxDistance,
		BlockHit& out_hit,
		const std::function<bool(int64_t in_x, int64_t in_y, int64_t in_z)>& in_isIgnored = {}
	);
}
