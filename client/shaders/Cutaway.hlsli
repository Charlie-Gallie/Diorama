#pragma once

// Which part of a ray from the camera is drawn while the player is in a room down in the ground. Included by the scene
// shader and by the engine, so the cursor picks exactly what is on screen.
//
// A ray that reaches the room is drawn from where it enters it, so none of the ground is ever drawn over it and
// everything in it is drawn whole. Buildings have nothing to do with this, as what is in the way of those is cut off the
// terrain itself

#include "SceneShared.hlsli"

#ifdef __cplusplus
	#include <cmath>

namespace solar::shader
{
	using float3 = Vec3;
	using glm::max;
	using glm::min;
	using std::floor;

	// Stands for the texture on this side
	struct CutawayColumns
	{
		const uint32_t* columns = nullptr;

		uint32_t Load(const int4& in_place) const
		{
			return columns[(in_place.z * cutawaySize + in_place.y) * cutawaySize + in_place.x];
		}
	};

	#define CUTAWAY_FUNCTION inline
	#define CUTAWAY_COLUMNS const CutawayColumns&
#else
	#define CUTAWAY_FUNCTION
	#define CUTAWAY_COLUMNS Texture3D<uint>
#endif

	// More columns than a ray can cross
	static const int maxCutawaySteps = 2 * cutawaySize + 4;

	struct CutawayRay
	{
		// Nothing nearer than this is drawn, and nothing at all once it is cutawayNever
		float start;

		// Nor is anything between these
		float gapStart;
		float gapEnd;
	};

	// How a ray is drawn. The origin is in blocks from the corner of the map, and the direction in blocks for each unit
	// of distance
	CUTAWAY_FUNCTION CutawayRay CutRay(CUTAWAY_COLUMNS in_columns, CutawayConstants in_map, float3 in_origin, float3 in_direction)
	{
		CutawayRay ray;
		ray.start = 0.0f;
		ray.gapStart = cutawayNever;
		ray.gapEnd = cutawayNever;

		const bool isRight = in_direction.x > 0.0f;
		const bool isForward = in_direction.z > 0.0f;
		const bool isDown = in_direction.y <= 0.0f;

		// Never quite level with an axis, so nothing divided by it has to be asked whether it is a number
		const float least = 0.000001f;
		const float3 inverse = float3(
			1.0f / (isRight ? max(in_direction.x, least) : min(in_direction.x, -least)),
			1.0f / (isDown ? min(in_direction.y, -least) : in_direction.y),
			1.0f / (isForward ? max(in_direction.z, least) : min(in_direction.z, -least))
		);

		// The walls the ray comes in through, which are cut down to a low edge. Something tall against one of those would
		// only show its back, so it goes with the wall
		const uint nearWalls = ((isRight ? 1u : 2u) | (isForward ? 4u : 8u)) << (uint)cutawayWallShift;

		for (int layer = 0; layer < cutawayCutLayers; ++layer)
		{
			if ((((uint)in_map.corner.w >> (uint)layer) & 1u) == 0u)
			{
				continue;
			}

			const int4 low = in_map.lows[layer];
			const int4 high = in_map.highs[layer];

			const float3 toLow = (float3(low.x, low.y, low.z) - in_origin) * inverse;
			const float3 toHigh = (float3(high.x, high.y, high.z) - in_origin) * inverse;

			float enter = max(max(isRight ? toLow.x : toHigh.x, isDown ? toHigh.y : toLow.y), max(isForward ? toLow.z : toHigh.z, 0.0f));
			const float end = min(min(isRight ? toHigh.x : toLow.x, isDown ? toLow.y : toHigh.y), isForward ? toHigh.z : toLow.z);

			int x = min(max((int)floor(in_origin.x + in_direction.x * enter), low.x), high.x - 1);
			int z = min(max((int)floor(in_origin.z + in_direction.z * enter), low.z), high.z - 1);

			// Whether it has come into the space yet
			bool isIn = false;

			for (int taken = 0; taken < maxCutawaySteps; ++taken)
			{
				if (enter >= end || x < 0 || z < 0 || x >= cutawaySize || z >= cutawaySize)
				{
					break;
				}

				const uint column = in_columns.Load(int4(x, z, high.w, 0));

				int reach = (int)((column >> (uint)cutawayReachShift) & (uint)cutawayReachMask);
				reach = isIn ? max(reach, (int)((column >> (uint)cutawayClearShift) & (uint)cutawayReachMask)) : reach;

				const float leaveX = ((float)(isRight ? x + reach : x - reach + 1) - in_origin.x) * inverse.x;
				const float leaveZ = ((float)(isForward ? z + reach : z - reach + 1) - in_origin.z) * inverse.z;
				const float leave = min(min(leaveX, leaveZ), end);

				const int bottom = (int)(column & (uint)cutawayHeightMask);
				const bool isCutShort = (column & nearWalls) != 0u;

				int top = (int)((column >> (uint)cutawayHighShift) & (uint)cutawayHeightMask);
				top = isCutShort ? min(top, bottom + low.w) : top;

				if (isIn == false)
				{
					const float toBottom = ((float)bottom - in_origin.y) * inverse.y;
					const float toTop = ((float)top - in_origin.y) * inverse.y;
					const float from = max(enter, isDown ? toTop : toBottom);

					if (from < min(leave, isDown ? toBottom : toTop))
					{
						ray.start = from;
						isIn = true;
					}
				}
				else if (isCutShort)
				{
					const float toCut = ((float)top - in_origin.y) * inverse.y;
					const float from = isDown ? enter : max(enter, toCut);
					const float to = isDown ? min(leave, toCut) : leave;

					if (from < to)
					{
						ray.gapStart = min(ray.gapStart, from);
						ray.gapEnd = to;
					}

					// Down past what has gone, which is where the world starts again
					if (to < leave)
					{
						break;
					}
				}
				else if (bottom == top)
				{
					// Out of the other side of the room
					break;
				}

				// Over the side it leaves by, and still beside the square on the other axis whatever rounding makes of it
				const int alongX = (int)floor(in_origin.x + in_direction.x * leave);
				const int alongZ = (int)floor(in_origin.z + in_direction.z * leave);
				const bool isOverX = leaveX <= leaveZ;

				x = isOverX ? (isRight ? x + reach : x - reach) : min(max(alongX, x - reach + 1), x + reach - 1);
				z = isOverX ? min(max(alongZ, z - reach + 1), z + reach - 1) : (isForward ? z + reach : z - reach);
				enter = leave;
			}

			if (isIn)
			{
				break;
			}

			// Nothing else is drawn around this one
			if (layer == cutawaySpaceLayer)
			{
				ray.start = cutawayNever;
			}
		}

		return ray;
	}

#ifdef __cplusplus
	#undef CUTAWAY_FUNCTION
	#undef CUTAWAY_COLUMNS
}
#endif
