#include "world/CharacterMotor.hpp"

#include "solar/world/Block.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace solar::world
{
	namespace
	{
		constexpr double blockMetres = static_cast<double>(blockVoxels) / voxelsPerMetre;

		// Stronger than real gravity, as in most games, because a real jump hangs in the air for
		// longer than feels responsive
		constexpr double gravity = 28.0;
		constexpr double terminalSpeed = 50.0;

		constexpr double stepHeight = blockMetres;

		// How fast it slides round a corner that catches it, in metres per second, and how much of a move can be to one side
		// for it to still count as straight on
		constexpr double cornerSpeed = 3.0;
		constexpr double straightOn = 0.3;

		// A move is split into pieces no longer than this, so a fast fall cannot pass through a block.
		// Shorter than a block is what lets MoveAxis check only the layer of blocks it moved into
		constexpr double maxStep = 0.2;

		// How much further than a step down is looked for the ground, as being exactly level with it is not touching it
		constexpr double reach = 0.01;

		// Keeps a box resting exactly on a block's face from counting the block on the far side of it
		constexpr double margin = 1e-7;

		int64_t BlockIndex(double in_metres)
		{
			// Further than any world goes, and well within what fits, as a module can ask about anywhere
			constexpr double furthest = 1e18;

			return static_cast<int64_t>(std::floor(std::clamp(in_metres / blockMetres, -furthest, furthest)));
		}

		// The box's extent along each axis, measured from its position
		struct Shape
		{
			double halfWidth = 0.0;
			double height = 0.0;
		};

		// Kept to sizes the motor can handle. A box wider than a block still works, it just checks more
		// blocks, but one with no size would fall through the floor
		Shape ShapeOf(const CharacterSettings& in_settings)
		{
			return {
				.halfWidth = std::clamp(static_cast<double>(in_settings.halfWidth), 0.05, 4.0),
				.height = std::clamp(static_cast<double>(in_settings.height), 0.1, 16.0),
			};
		}

		void BoxExtent(const Shape& in_shape, int in_axis, double& out_below, double& out_above)
		{
			out_below = in_axis == 1 ? 0.0 : -in_shape.halfWidth;
			out_above = in_axis == 1 ? in_shape.height : in_shape.halfWidth;
		}

		// The blocks the box touches, as an inclusive range per axis
		void BlockRanges(const Shape& in_shape, const double (&in_position)[3], int64_t (&out_low)[3], int64_t (&out_high)[3])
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
						if (in_terrain.IsSolid(x, y, z))
						{
							return true;
						}
					}
				}
			}

			return false;
		}

		// Moves along one axis, stopping against the first solid block. True if something was in the way
		bool MoveAxis(const Terrain& in_terrain, const Shape& in_shape, int in_axis, double in_distance, DVec3& inout_position)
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

		bool Overlaps(const Terrain& in_terrain, const Shape& in_shape, const DVec3& in_position)
		{
			const double position[3] = { in_position.x, in_position.y, in_position.z };

			int64_t low[3];
			int64_t high[3];
			BlockRanges(in_shape, position, low, high);

			return AnySolid(in_terrain, low, high);
		}

		// Climbs a ledge one block high by trying the same move a block higher. Only a step if the
		// space above it is clear and the move then goes through, otherwise it is a wall
		bool TryStep(const Terrain& in_terrain, const Shape& in_shape, int in_axis, double in_distance, DVec3& inout_position)
		{
			DVec3 raised = inout_position;
			raised.y += stepHeight;

			if (Overlaps(in_terrain, in_shape, raised) || MoveAxis(in_terrain, in_shape, in_axis, in_distance, raised))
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

		// Moves along the wall towards its nearest end, if that is near enough and the way past it is clear
		bool SlipRound(const Terrain& in_terrain, const Shape& in_shape, int in_axis, double in_distance, double in_furthest, double in_slide, DVec3& inout_position)
		{
			const int across = in_axis == 0 ? 2 : 0;
			const double at = Component(inout_position, across);

			// From each edge of the box to the next block it could be clear of
			const double low = (at - in_shape.halfWidth) / blockMetres;
			const double high = (at + in_shape.halfWidth) / blockMetres;
			const double up = (std::ceil(low - margin) - low) * blockMetres;
			const double down = (high - std::floor(high + margin)) * blockMetres;

			for (const double needed : { std::min(up, down), std::max(up, down) })
			{
				if (needed <= margin || needed > in_furthest)
				{
					continue;
				}

				const double side = needed == up ? 1.0 : -1.0;
				DVec3 round = inout_position;
				Component(round, across) = at + side * needed;

				if (Overlaps(in_terrain, in_shape, round))
				{
					continue;
				}

				DVec3 past = round;

				if (MoveAxis(in_terrain, in_shape, in_axis, in_distance, past) == false)
				{
					Component(inout_position, across) = at + side * std::min(needed, in_slide);
					return true;
				}
			}

			return false;
		}

		double Limit(float in_value, double in_most)
		{
			return std::clamp(static_cast<double>(in_value), 0.0, in_most);
		}
	}

	bool CharacterOverlaps(const Terrain& in_terrain, const CharacterSettings& in_settings, const DVec3& in_position)
	{
		return Overlaps(in_terrain, ShapeOf(in_settings), in_position);
	}

	bool FindGround(const Terrain& in_terrain, double in_x, double in_z, double in_fromY, double in_toY, double& out_height)
	{
		bool found = false;
		double highest = -std::numeric_limits<double>::infinity();

		const int64_t x = BlockIndex(in_x);
		const int64_t z = BlockIndex(in_z);

		const int64_t lowest = BlockIndex(std::max(in_toY, -furthestHeight));

		for (int64_t y = BlockIndex(std::min(in_fromY, furthestHeight)); y >= lowest; --y)
		{
			const ChunkCoord chunk = ChunkOf(x, y, z);

			// Nothing in it, so on to the top of the one below
			if (in_terrain.FindChunk(chunk) == nullptr)
			{
				y = chunk.y * chunkBlocks;
				continue;
			}

			if (in_terrain.IsSolid(x, y, z))
			{
				highest = static_cast<double>(y + 1) * blockMetres;
				found = true;
				break;
			}
		}

		out_height = highest;

		return found;
	}

	double StepCharacter(const Terrain& in_terrain, const CharacterSettings& in_settings, const CharacterMove& in_move, double in_deltaTime, DVec3& inout_position, CharacterState& inout_state)
	{
		CharacterState& state = inout_state;
		DVec3& position = inout_position;
		const Shape shape = ShapeOf(in_settings);

		// Something solid appeared around it, most likely the terrain being regenerated, so it climbs
		// out rather than being stuck inside
		for (int attempt = 0; attempt < 64; ++attempt)
		{
			if (Overlaps(in_terrain, shape, position))
			{
				position.y = static_cast<double>(BlockIndex(position.y) + 1) * blockMetres;
				state.velocity = {};
			}
			else
			{
				break;
			}
		}

		// Just off an edge or between two steps of a stair still counts as standing
		const float deltaTime = static_cast<float>(in_deltaTime);
		const bool isStanding = state.onGround || (state.isJumping == false && state.airTime <= in_settings.lateJump);

		// Horizontal speed eases towards what was asked for, quickly on the ground and slowly in the
		// air, so a jump keeps most of the speed it started with
		double moveX = in_move.x;
		double moveZ = in_move.z;

		if (const double length = std::hypot(moveX, moveZ); length > 1.0)
		{
			moveX /= length;
			moveZ /= length;
		}

		const double speed = Limit(in_move.sprint ? in_settings.sprintSpeed : in_settings.walkSpeed, 100.0);

		double changeX = moveX * speed - state.velocity.x;
		double changeZ = moveZ * speed - state.velocity.z;

		const bool isSlowing = changeX * state.velocity.x + changeZ * state.velocity.z < 0.0;
		const float acceleration = isStanding ? (isSlowing ? in_settings.deceleration : in_settings.acceleration) : in_settings.airAcceleration;
		const double maxChange = Limit(acceleration, 10000.0) * in_deltaTime;

		if (const double change = std::hypot(changeX, changeZ); change > maxChange)
		{
			changeX *= maxChange / change;
			changeZ *= maxChange / change;
		}

		state.velocity.x += changeX;
		state.velocity.z += changeZ;

		state.sinceJumpWanted = in_move.jump ? 0.0f : state.sinceJumpWanted + deltaTime;

		if (isStanding && state.sinceJumpWanted <= in_settings.earlyJump)
		{
			state.velocity.y = std::sqrt(2.0 * gravity * Limit(in_settings.jumpHeight, 100.0));
			state.isJumping = true;
			state.sinceJumpWanted = in_settings.earlyJump + deltaTime;
		}

		state.velocity.y = std::max(state.velocity.y - gravity * in_deltaTime, -terminalSpeed);

		const DVec3 total = state.velocity * in_deltaTime;
		const double longest = std::max({ std::abs(total.x), std::abs(total.y), std::abs(total.z) });
		const int pieces = std::max(1, static_cast<int>(std::ceil(longest / maxStep)));
		const DVec3 piece = total * (1.0 / pieces);

		const bool wasOnGround = state.onGround;

		// Vertical first, so whether it is standing on something is known before it walks
		state.onGround = false;
		state.wallX = 0.0f;
		state.wallZ = 0.0f;

		double climbed = 0.0;

		for (int index = 0; index < pieces; ++index)
		{
			if (MoveAxis(in_terrain, shape, 1, piece.y, position))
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

				const DVec3 before = position;

				if (MoveAxis(in_terrain, shape, axis, distance, position))
				{
					DVec3 stepped = before;

					const bool isStraight = std::abs(axis == 0 ? moveZ : moveX) <= straightOn * std::abs(axis == 0 ? moveX : moveZ);

					if (state.onGround && TryStep(in_terrain, shape, axis, distance, stepped))
					{
						position = stepped;
						climbed += stepHeight;
					}
					else if (isStraight == false || SlipRound(in_terrain, shape, axis, distance, Limit(in_settings.cornerSlip, 1.0), cornerSpeed * in_deltaTime / pieces, position) == false)
					{
						Component(state.velocity, axis) = 0.0;
						(axis == 0 ? state.wallX : state.wallZ) = distance > 0.0 ? -1.0f : 1.0f;
					}
				}
			}
		}

		// Down as well, so it keeps its footing on stairs and slopes rather than falling off every step
		if (wasOnGround && state.onGround == false && state.isJumping == false)
		{
			constexpr int stepPieces = 2;
			DVec3 lower = position;

			for (int index = 0; index < stepPieces && state.onGround == false; ++index)
			{
				state.onGround = MoveAxis(in_terrain, shape, 1, -(stepHeight + reach) / stepPieces, lower);
			}

			if (state.onGround)
			{
				climbed -= position.y - lower.y;
				position = lower;
				state.velocity.y = 0.0;
			}
		}

		state.airTime = state.onGround ? 0.0f : state.airTime + deltaTime;
		state.isJumping = state.isJumping && state.onGround == false;

		return climbed;
	}

	bool RaycastBlocks(
		const Terrain& in_terrain,
		const DVec3& in_origin,
		const DVec3& in_direction,
		double in_maxDistance,
		BlockHit& out_hit,
		const std::function<bool(int64_t in_x, int64_t in_y, int64_t in_z)>& in_isIgnored
	)
	{
		const double length = std::sqrt(in_direction.x * in_direction.x + in_direction.y * in_direction.y + in_direction.z * in_direction.z);

		if (length == 0.0 || std::isfinite(length) == false)
		{
			return false;
		}

		// Amanatides and Woo, as the renderer walks blocks: step into whichever neighbouring block the
		// ray reaches first, measured in metres along the ray
		const double origin[3] = { in_origin.x, in_origin.y, in_origin.z };
		const double direction[3] = { in_direction.x / length, in_direction.y / length, in_direction.z / length };

		int64_t block[3];
		int step[3];
		double next[3];
		double delta[3];

		for (int axis = 0; axis < 3; ++axis)
		{
			block[axis] = BlockIndex(origin[axis]);
			step[axis] = direction[axis] > 0.0 ? 1 : (direction[axis] < 0.0 ? -1 : 0);

			if (step[axis] == 0)
			{
				next[axis] = std::numeric_limits<double>::infinity();
				delta[axis] = std::numeric_limits<double>::infinity();
				continue;
			}

			const double boundary = static_cast<double>(block[axis] + (step[axis] > 0 ? 1 : 0)) * blockMetres;
			next[axis] = (boundary - origin[axis]) / direction[axis];
			delta[axis] = blockMetres / std::abs(direction[axis]);
		}

		double distance = 0.0;
		int enteredAxis = -1;

		while (distance <= in_maxDistance)
		{
			if (BlockTypeOf(in_terrain.GetBlock(block[0], block[1], block[2])) != airBlock && (in_isIgnored == nullptr || in_isIgnored(block[0], block[1], block[2]) == false))
			{
				out_hit = {};

				for (int axis = 0; axis < 3; ++axis)
				{
					out_hit.block[axis] = block[axis];
				}

				if (enteredAxis >= 0)
				{
					out_hit.normal[enteredAxis] = -step[enteredAxis];
				}

				out_hit.distance = distance;
				out_hit.point = {
					origin[0] + direction[0] * distance,
					origin[1] + direction[1] * distance,
					origin[2] + direction[2] * distance,
				};

				return true;
			}

			enteredAxis = 0;

			if (next[1] < next[enteredAxis])
			{
				enteredAxis = 1;
			}

			if (next[2] < next[enteredAxis])
			{
				enteredAxis = 2;
			}

			distance = next[enteredAxis];
			next[enteredAxis] += delta[enteredAxis];
			block[enteredAxis] += step[enteredAxis];
		}

		return false;
	}
}
