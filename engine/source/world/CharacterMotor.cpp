#include "world/CharacterMotor.hpp"

#include "solar/world/Block.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace solar::world
{
	namespace
	{
		constexpr double blockMetres = static_cast<double>(blockVoxels) / voxelsPerMetre;

		// Metres per second, and metres per second gained or lost each second
		constexpr double walkSpeed = 4.5;
		constexpr double sprintSpeed = 7.5;
		constexpr double groundAcceleration = 50.0;
		constexpr double airAcceleration = 12.0;

		// Stronger than real gravity, as in most games, because a real jump hangs in the air for
		// longer than feels responsive
		constexpr double gravity = 28.0;
		constexpr double terminalSpeed = 50.0;

		// High enough to clear two blocks, since one is climbed by stepping
		constexpr double jumpHeight = 1.15;

		constexpr double stepHeight = blockMetres;

		// A move is split into pieces no longer than this, so a fast fall cannot pass through a block.
		// Shorter than a block is what lets MoveAxis check only the layer of blocks it moved into
		constexpr double maxStep = 0.2;

		// Keeps a box resting exactly on a block's face from counting the block on the far side of it
		constexpr double margin = 1e-7;

		int64_t BlockIndex(double in_metres)
		{
			return static_cast<int64_t>(std::floor(in_metres / blockMetres));
		}

		bool IsSolid(const Terrain& in_terrain, int64_t in_x, int64_t in_y, int64_t in_z)
		{
			return BlockTypeOf(in_terrain.GetBlock(in_x, in_y, in_z)) != airBlock;
		}

		// The box's extent along each axis, measured from its position
		void BoxExtent(const CharacterShape& in_shape, int in_axis, double& out_below, double& out_above)
		{
			out_below = in_axis == 1 ? 0.0 : -in_shape.halfWidth;
			out_above = in_axis == 1 ? in_shape.height : in_shape.halfWidth;
		}

		// The blocks the box touches, as an inclusive range per axis
		void BlockRanges(const CharacterShape& in_shape, const double (&in_position)[3], int64_t (&out_low)[3], int64_t (&out_high)[3])
		{
			for (int axis = 0; axis < 3; ++axis)
			{
				double below = 0.0;
				double above = 0.0;
				BoxExtent(in_shape, axis, below, above);

				out_low[axis] = BlockIndex(in_position[axis] + below + margin);
				out_high[axis] = BlockIndex(in_position[axis] + above - margin);
			}
		}

		bool AnySolid(const Terrain& in_terrain, const int64_t (&in_low)[3], const int64_t (&in_high)[3])
		{
			for (int64_t z = in_low[2]; z <= in_high[2]; ++z)
			{
				for (int64_t y = in_low[1]; y <= in_high[1]; ++y)
				{
					for (int64_t x = in_low[0]; x <= in_high[0]; ++x)
					{
						if (IsSolid(in_terrain, x, y, z))
						{
							return true;
						}
					}
				}
			}

			return false;
		}

		// Moves along one axis, stopping against the first solid block. True if something was in the way
		bool MoveAxis(const Terrain& in_terrain, const CharacterShape& in_shape, int in_axis, double in_distance, DVec3& inout_position)
		{
			double position[3] = { inout_position.x, inout_position.y, inout_position.z };
			position[in_axis] += in_distance;

			int64_t low[3];
			int64_t high[3];
			BlockRanges(in_shape, position, low, high);

			// A move is shorter than a block, so the only blocks that can newly be in the way are the
			// layer the leading face moved into
			const int64_t layer = in_distance > 0.0 ? high[in_axis] : low[in_axis];
			low[in_axis] = layer;
			high[in_axis] = layer;

			const bool blocked = AnySolid(in_terrain, low, high);

			if (blocked)
			{
				double below = 0.0;
				double above = 0.0;
				BoxExtent(in_shape, in_axis, below, above);

				// Up against the face of the block that was in the way
				position[in_axis] = in_distance > 0.0
					? static_cast<double>(layer) * blockMetres - above
					: static_cast<double>(layer + 1) * blockMetres - below;
			}

			inout_position = { position[0], position[1], position[2] };

			return blocked;
		}

		// Climbs a ledge one block high by trying the same move a block higher. Only a step if the
		// space above it is clear and the move then goes through, otherwise it is a wall
		bool TryStep(const Terrain& in_terrain, const CharacterShape& in_shape, int in_axis, double in_distance, DVec3& inout_position)
		{
			DVec3 raised = inout_position;
			raised.y += stepHeight;

			if (CharacterOverlaps(in_terrain, in_shape, raised) || MoveAxis(in_terrain, in_shape, in_axis, in_distance, raised))
			{
				return false;
			}

			inout_position = raised;

			return true;
		}

		double& Component(DVec3& inout_vector, int in_axis)
		{
			if (in_axis == 0)
			{
				return inout_vector.x;
			}

			return in_axis == 1 ? inout_vector.y : inout_vector.z;
		}

		double Component(const DVec3& in_vector, int in_axis)
		{
			if (in_axis == 0)
			{
				return in_vector.x;
			}

			return in_axis == 1 ? in_vector.y : in_vector.z;
		}
	}

	bool CharacterOverlaps(const Terrain& in_terrain, const CharacterShape& in_shape, const DVec3& in_position)
	{
		const double position[3] = { in_position.x, in_position.y, in_position.z };

		int64_t low[3];
		int64_t high[3];
		BlockRanges(in_shape, position, low, high);

		return AnySolid(in_terrain, low, high);
	}

	bool FindGround(const Terrain& in_terrain, double in_x, double in_z, double in_fromY, double in_toY, double& out_height)
	{
		const int64_t x = BlockIndex(in_x);
		const int64_t z = BlockIndex(in_z);

		for (int64_t y = BlockIndex(in_fromY); y >= BlockIndex(in_toY); --y)
		{
			if (IsSolid(in_terrain, x, y, z))
			{
				out_height = static_cast<double>(y + 1) * blockMetres;
				return true;
			}
		}

		return false;
	}

	void StepCharacter(const Terrain& in_terrain, const CharacterShape& in_shape, const CharacterCommand& in_command, double in_deltaTime, CharacterState& inout_state)
	{
		CharacterState& state = inout_state;

		// Something solid appeared around it, most likely the terrain being regenerated, so it climbs
		// out rather than being stuck inside
		for (int attempt = 0; attempt < 64 && CharacterOverlaps(in_terrain, in_shape, state.position); ++attempt)
		{
			state.position.y = static_cast<double>(BlockIndex(state.position.y) + 1) * blockMetres;
			state.velocity = {};
		}

		// Horizontal speed eases towards what was asked for, quickly on the ground and slowly in the
		// air, so a jump keeps most of the speed it started with
		double moveX = in_command.moveX;
		double moveZ = in_command.moveZ;

		if (const double length = std::hypot(moveX, moveZ); length > 1.0)
		{
			moveX /= length;
			moveZ /= length;
		}

		const double speed = in_command.sprint ? sprintSpeed : walkSpeed;
		const double maxChange = (state.onGround ? groundAcceleration : airAcceleration) * in_deltaTime;

		double changeX = moveX * speed - state.velocity.x;
		double changeZ = moveZ * speed - state.velocity.z;

		if (const double change = std::hypot(changeX, changeZ); change > maxChange)
		{
			changeX *= maxChange / change;
			changeZ *= maxChange / change;
		}

		state.velocity.x += changeX;
		state.velocity.z += changeZ;

		if (in_command.jump && state.onGround)
		{
			state.velocity.y = std::sqrt(2.0 * gravity * jumpHeight);
		}

		state.velocity.y = std::max(state.velocity.y - gravity * in_deltaTime, -terminalSpeed);

		const DVec3 total = state.velocity * in_deltaTime;
		const double longest = std::max({ std::abs(total.x), std::abs(total.y), std::abs(total.z) });
		const int pieces = std::max(1, static_cast<int>(std::ceil(longest / maxStep)));
		const DVec3 piece = total * (1.0 / pieces);

		// Vertical first, so whether it is standing on something is known before it walks
		state.onGround = false;

		for (int index = 0; index < pieces; ++index)
		{
			if (MoveAxis(in_terrain, in_shape, 1, piece.y, state.position))
			{
				state.onGround = state.onGround || piece.y < 0.0;
				state.velocity.y = 0.0;
			}

			for (const int axis : { 0, 2 })
			{
				const double distance = Component(piece, axis);

				if (distance == 0.0)
				{
					continue;
				}

				const DVec3 before = state.position;

				if (MoveAxis(in_terrain, in_shape, axis, distance, state.position))
				{
					DVec3 stepped = before;

					if (state.onGround && TryStep(in_terrain, in_shape, axis, distance, stepped))
					{
						state.position = stepped;
					}
					else
					{
						Component(state.velocity, axis) = 0.0;
					}
				}
			}
		}
	}
}
