#include "SeeThrough.hpp"

#include "SceneShared.hlsli"
#include "solar/render/Camera.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>

namespace solar
{
	namespace
	{
		constexpr int sizeX = shader::seeThroughSizeX;
		constexpr int sizeY = shader::seeThroughSizeY;
		constexpr int sizeZ = shader::seeThroughSizeZ;
		constexpr int cellCount = sizeX * sizeY * sizeZ;

		constexpr int strideY = sizeX;
		constexpr int strideZ = sizeX * sizeY;

		constexpr double blockMetres = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;

		// The box moves this many blocks at a time, so it is not shifted at every step the player takes
		constexpr int boxStep = 8;
		constexpr int blocksBelow = 16;
		constexpr int blocksTowardsCamera = 16;

		constexpr float searchInterval = 0.1f;

		// Seconds to fade out and to come back. Slower to return, so brushing past a post does not flicker
		constexpr float fadeTime = 0.25f;
		constexpr float returnTime = 0.45f;

		// The player is eight blocks tall
		constexpr int eyeHeight = 6;

		// Blocks from the floor to just above a door
		constexpr int doorHeight = 10;

		// How far the player sees, in blocks, and where that starts to give out. Inside the box from
		// wherever in it the player is
		constexpr float seenReach = 39.0f;
		constexpr float seenFull = 28.0f;

		// How much of a cell has to be in view of the player, out of 255
		constexpr int visibleEnough = 96;

		constexpr int viewMapSize = 256;

		// More than any building that fits in the box has
		constexpr int joinedLimit = 60000;

		constexpr int CellIndex(int in_x, int in_y, int in_z)
		{
			return in_z * strideZ + in_y * strideY + in_x;
		}

		bool IsInside(const IVec3& in_cell)
		{
			return in_cell.x >= 0 && in_cell.y >= 0 && in_cell.z >= 0 && in_cell.x < sizeX && in_cell.y < sizeY && in_cell.z < sizeZ;
		}

		int64_t FloorDivide(int64_t in_value, int64_t in_divisor)
		{
			const int64_t quotient = in_value / in_divisor;
			return in_value % in_divisor < 0 ? quotient - 1 : quotient;
		}

		uint8_t LevelAt(float in_distance, float in_full, float in_reach)
		{
			return static_cast<uint8_t>(255.0f * glm::clamp((in_reach - in_distance) / (in_reach - in_full), 0.0f, 1.0f));
		}
	}

	SeeThroughSearch::SeeThroughSearch() :
		solid(cellCount),
		covered(cellCount),
		visible(cellCount),
		visited(cellCount),
		viewMap(viewMapSize * viewMapSize),
		spreadMap(viewMapSize * viewMapSize),
		fadeTarget(cellCount),
		seenTarget(cellCount)
	{
	}

	void SeeThroughSearch::GatherBlocks(const world::Terrain& in_terrain)
	{
		std::fill(solid.begin(), solid.end(), uint8_t{ 0 });

		const glm::i64vec3 end = minBlock + glm::i64vec3(sizeX, sizeY, sizeZ);

		for (int64_t chunkZ = FloorDivide(minBlock.z, world::chunkBlocks); chunkZ * world::chunkBlocks < end.z; ++chunkZ)
		{
			for (int64_t chunkY = FloorDivide(minBlock.y, world::chunkBlocks); chunkY * world::chunkBlocks < end.y; ++chunkY)
			{
				for (int64_t chunkX = FloorDivide(minBlock.x, world::chunkBlocks); chunkX * world::chunkBlocks < end.x; ++chunkX)
				{
					const world::Chunk* const chunk = in_terrain.FindChunk({ chunkX, chunkY, chunkZ });

					if (chunk == nullptr)
					{
						continue;
					}

					const IVec3 corner(glm::i64vec3(chunkX, chunkY, chunkZ) * static_cast<int64_t>(world::chunkBlocks) - minBlock);
					const IVec3 from = glm::max(-corner, IVec3(0));
					const IVec3 to = glm::min(IVec3(sizeX, sizeY, sizeZ) - corner, IVec3(world::chunkBlocks));

					for (int z = from.z; z < to.z; ++z)
					{
						for (int y = from.y; y < to.y; ++y)
						{
							const world::BlockEntry* const source = &chunk->blocks[world::ChunkBlockIndex(0, y, z)];
							uint8_t* const destination = &solid[CellIndex(corner.x + from.x, corner.y + y, corner.z + z)];

							for (int x = from.x; x < to.x; ++x)
							{
								destination[x - from.x] = world::BlockTypeOf(source[x]) != world::airBlock ? 1 : 0;
							}
						}
					}
				}
			}
		}

	}

	// Air with something solid anywhere above it, a layer at a time from the top
	void SeeThroughSearch::FindCovered()
	{
		std::fill(covered.begin(), covered.end(), uint8_t{ 0 });

		for (int z = 0; z < sizeZ; ++z)
		{
			uint8_t above[sizeX] = {};

			for (int y = sizeY - 1; y >= 0; --y)
			{
				const int row = CellIndex(0, y, z);

				for (int x = 0; x < sizeX; ++x)
				{
					covered[row + x] = above[x] & static_cast<uint8_t>(solid[row + x] ^ 1);
					above[x] |= solid[row + x];
				}
			}
		}
	}

	// Light spreading out from the eye a cell at a time. Each cell takes from the three nearer ones,
	// weighted by which way the eye lies, so every cell is worked out once however far it is, where a ray
	// to each would cross the same blocks again and again
	void SeeThroughSearch::FindVisible(const IVec3& in_eye)
	{
		std::fill(visible.begin(), visible.end(), uint8_t{ 0 });

		if (IsInside(in_eye) == false)
		{
			return;
		}

		const int reach = static_cast<int>(seenReach);

		// 65536 over the distance, to divide with a multiply
		static const std::vector<uint32_t> inverse = []
		{
			std::vector<uint32_t> table(sizeX + sizeY + sizeZ + 1, 0);

			for (size_t index = 1; index < table.size(); ++index)
			{
				table[index] = static_cast<uint32_t>(65536 / index);
			}

			return table;
		}();

		visible[CellIndex(in_eye.x, in_eye.y, in_eye.z)] = 255;

		for (int octant = 0; octant < 8; ++octant)
		{
			const IVec3 step((octant & 1) != 0 ? 1 : -1, (octant & 2) != 0 ? 1 : -1, (octant & 4) != 0 ? 1 : -1);

			const int endX = std::min(reach, step.x > 0 ? sizeX - 1 - in_eye.x : in_eye.x);
			const int endY = step.y > 0 ? sizeY - 1 - in_eye.y : in_eye.y;
			const int endZ = std::min(reach, step.z > 0 ? sizeZ - 1 - in_eye.z : in_eye.z);

			for (int dz = 0; dz <= endZ; ++dz)
			{
				for (int dy = 0; dy <= endY; ++dy)
				{
					int index = CellIndex(in_eye.x, in_eye.y + dy * step.y, in_eye.z + dz * step.z);

					for (int dx = 0; dx <= endX; ++dx, index += step.x)
					{
						const int total = dx + dy + dz;

						if (total == 0 || solid[index] != 0)
						{
							continue;
						}

						uint32_t sum = 0;

						if (dx > 0) { sum += static_cast<uint32_t>(dx) * visible[index - step.x]; }
						if (dy > 0) { sum += static_cast<uint32_t>(dy) * visible[index - step.y * strideY]; }
						if (dz > 0) { sum += static_cast<uint32_t>(dz) * visible[index - step.z * strideZ]; }

						// Rounded up, or the division would lose a little at every step
						visible[index] = static_cast<uint8_t>(std::min<uint32_t>(255, (sum * inverse[total] + 65535) >> 16));
					}
				}
			}
		}
	}

	// What the player sees that has something over it. A column of air counts as a whole once any of it is
	// in view, so the floor behind a counter is not left as a dark patch in the player's own room
	void SeeThroughSearch::FindSeen(const IVec3& in_eye)
	{
		const int reach = static_cast<int>(seenReach);

		for (int z = std::max(0, in_eye.z - reach); z <= std::min(sizeZ - 1, in_eye.z + reach); ++z)
		{
			for (int x = std::max(0, in_eye.x - reach); x <= std::min(sizeX - 1, in_eye.x + reach); ++x)
			{
				const float distance = glm::length(Vec2(static_cast<float>(x - in_eye.x), static_cast<float>(z - in_eye.z)));
				const uint8_t level = LevelAt(distance, seenFull, seenReach);

				if (level == 0)
				{
					continue;
				}

				int runStart = -1;
				bool isRunSeen = false;

				for (int y = 0; y <= sizeY; ++y)
				{
					const int index = CellIndex(x, y, z);

					if (y < sizeY && covered[index] != 0)
					{
						runStart = runStart < 0 ? y : runStart;
						isRunSeen |= visible[index] >= visibleEnough;
						continue;
					}

					// Under an awning or the eaves is outside, however well it can be seen through the door.
					// Judged at eye height, since crates and hedges would shut it in lower down
					if (isRunSeen && IsIndoors({ x, std::clamp(in_eye.y, runStart, y - 1), z }))
					{
						for (int seenY = runStart; seenY < y; ++seenY)
						{
							seenTarget[CellIndex(x, seenY, z)] = level;
							AddToViewMap(x, seenY, z, level);
						}
					}

					runStart = -1;
					isRunSeen = false;
				}
			}
		}
	}

	// The highest the space around the player reaches, so walking under a slope does not change it
	int SeeThroughSearch::FindCeiling(const IVec3& in_eye) const
	{
		constexpr int nearReach = 10;
		int highest = in_eye.y;

		for (int z = std::max(0, in_eye.z - nearReach); z <= std::min(sizeZ - 1, in_eye.z + nearReach); ++z)
		{
			for (int x = std::max(0, in_eye.x - nearReach); x <= std::min(sizeX - 1, in_eye.x + nearReach); ++x)
			{
				int y = in_eye.y;

				while (y < sizeY && seenTarget[CellIndex(x, y, z)] != 0)
				{
					++y;
				}

				highest = std::max(highest, y);
			}
		}

		return highest;
	}

	// Walls all round but for one way out at most, so a doorway counts and an awning does not
	bool SeeThroughSearch::IsIndoors(const IVec3& in_eye) const
	{
		constexpr IVec3 directions[] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

		if (IsInside(in_eye) == false || covered[CellIndex(in_eye.x, in_eye.y, in_eye.z)] == 0)
		{
			return false;
		}

		int waysOut = 0;

		for (const IVec3& direction : directions)
		{
			for (IVec3 cell = in_eye; IsInside(cell); cell += direction)
			{
				const int index = CellIndex(cell.x, cell.y, cell.z);

				if (solid[index] != 0)
				{
					break;
				}

				if (covered[index] == 0)
				{
					++waysOut;
					break;
				}
			}
		}

		return waysOut <= 1;
	}

	float SeeThroughSearch::DepthOf(int in_x, int in_y, int in_z) const
	{
		return glm::dot(Vec3(in_x + 0.5f, in_y + 0.5f, in_z + 0.5f) - cameraPosition, forward);
	}

	void SeeThroughSearch::ClearViewMap()
	{
		std::fill(viewMap.begin(), viewMap.end(), ViewTexel{ std::numeric_limits<float>::max(), 0.0f, 0 });
	}

	void SeeThroughSearch::AddToViewMap(int in_x, int in_y, int in_z, uint8_t in_level)
	{
		const Vec3 from = Vec3(in_x + 0.5f, in_y + 0.5f, in_z + 0.5f) - cameraPosition;
		const float depth = glm::dot(from, forward);

		if (depth <= 1.0f)
		{
			return;
		}

		// At the middle of the cell, and spread over its neighbours once everything is in
		const float scale = viewScale / depth;
		const int column = static_cast<int>(glm::dot(from, right) * scale + viewMapSize * 0.5f);
		const int row = static_cast<int>(glm::dot(from, up) * scale + viewMapSize * 0.5f);

		if (column < 1 || row < 1 || column >= viewMapSize - 1 || row >= viewMapSize - 1)
		{
			return;
		}

		ViewTexel& texel = viewMap[row * viewMapSize + column];
		texel.nearest = std::min(texel.nearest, depth);
		texel.furthest = std::max(texel.furthest, depth);
		texel.level = std::max(texel.level, in_level);
	}

	// A cell seen corner on covers more than the texel its middle lands in, so each texel takes the furthest
	// of itself and its neighbours. That reaches a little over the edges, which IsFacingSeen makes up for
	void SeeThroughSearch::SpreadViewMap()
	{
		spreadMap = viewMap;

		for (int y = 1; y < viewMapSize - 1; ++y)
		{
			for (int x = 1; x < viewMapSize - 1; ++x)
			{
				ViewTexel& result = spreadMap[y * viewMapSize + x];
				result = { 0.0f, 0.0f, 0 };

				for (int offsetY = -1; offsetY <= 1; ++offsetY)
				{
					for (int offsetX = -1; offsetX <= 1; ++offsetX)
					{
						const ViewTexel& texel = viewMap[(y + offsetY) * viewMapSize + x + offsetX];

						if (texel.level > 0)
						{
							result.nearest = std::max(result.nearest, texel.nearest);
							result.furthest = std::max(result.furthest, texel.furthest);
							result.level = std::max(result.level, texel.level);
						}
					}
				}
			}
		}

		viewMap.swap(spreadMap);
	}

	// Whether the camera sees this block from inside the space the player sees, like a floor, a far wall or a
	// table, rather than through something
	bool SeeThroughSearch::IsFacingSeen(int in_x, int in_y, int in_z) const
	{
		const int nextX = in_x + (forward.x > 0.0f ? -1 : 1);
		const int nextY = in_y + (forward.y > 0.0f ? -1 : 1);
		const int nextZ = in_z + (forward.z > 0.0f ? -1 : 1);

		const auto isSeen = [&](int in_atX, int in_atY, int in_atZ)
		{
			return IsInside({ in_atX, in_atY, in_atZ }) && seenTarget[CellIndex(in_atX, in_atY, in_atZ)] != 0;
		};

		return isSeen(nextX, in_y, in_z) || isSeen(in_x, nextY, in_z) || isSeen(in_x, in_y, nextZ);
	}

	// Whether this is the camera's side of an outside wall. The top of such a wall and the sides of its door
	// can be seen from inside, but it still stands between the camera and the room
	bool SeeThroughSearch::IsOuterWall(int in_x, int in_y, int in_z) const
	{
		// Blocks, enough for a wall with an awning on it
		constexpr int thickest = 5;

		const IVec3 alongX(forward.x > 0.0f ? -1 : 1, 0, 0);
		const IVec3 alongZ(0, 0, forward.z > 0.0f ? -1 : 1);
		const Vec2 toCamera(std::abs(cameraPosition.x - static_cast<float>(in_x)), std::abs(cameraPosition.z - static_cast<float>(in_z)));

		// The way that leads most directly to the camera, or the other if the wall runs along it
		const bool isMostlyX = toCamera.x > toCamera.y;

		for (const IVec3& step : { isMostlyX ? alongX : alongZ, isMostlyX ? alongZ : alongX })
		{
			IVec3 cell(in_x, in_y, in_z);

			for (int distance = 1; distance <= thickest; ++distance)
			{
				cell += step;

				if (IsInside(cell) == false)
				{
					return false;
				}

				const int index = CellIndex(cell.x, cell.y, cell.z);

				if (solid[index] == 0)
				{
					return seenTarget[index] == 0;
				}
			}
		}

		return false;
	}

	// Air fades along with the solid blocks, because the edge of the box stands in for everything between it
	// and the camera.
	//
	// From in_overhead up, a block hanging inside the space goes too, such as a beam, as long as the player
	// sees something past it
	void SeeThroughSearch::FadeInFrontOfViewMap(int in_overhead)
	{
		// Blocks. Less than one, since a wall may be a single block thick
		constexpr float clearance = 0.4f;

		SpreadViewMap();

		for (int z = 0; z < sizeZ; ++z)
		{
			for (int y = 0; y < sizeY; ++y)
			{
				Vec3 from = Vec3(0.5f, y + 0.5f, z + 0.5f) - cameraPosition;
				float depth = glm::dot(from, forward);
				float across = glm::dot(from, right);
				float height = glm::dot(from, up);

				uint8_t* const targets = &fadeTarget[CellIndex(0, y, z)];

				for (int x = 0; x < sizeX; ++x, depth += forward.x, across += right.x, height += up.x)
				{
					if (depth <= 1.0f)
					{
						continue;
					}

					const float scale = viewScale / depth;
					const float column = across * scale + viewMapSize * 0.5f;
					const float row = height * scale + viewMapSize * 0.5f;

					if (column < 0.0f || row < 0.0f || column >= viewMapSize || row >= viewMapSize)
					{
						continue;
					}

					const ViewTexel& texel = viewMap[static_cast<int>(row) * viewMapSize + static_cast<int>(column)];

					if (texel.level <= targets[x])
					{
						continue;
					}

					const bool isInFront = depth < texel.nearest - clearance && IsFacingSeen(x, y, z) == false;

					// Things the space reaches past, so only the furthest of it is behind them
					const bool isWithin = isInFront == false
						&& depth < texel.furthest - 2.0f
						&& solid[CellIndex(x, y, z)] != 0
						&& (y >= in_overhead || (hasCeiling && y >= feet.y && IsOuterWall(x, y, z)));

					if (isInFront || isWithin)
					{
						targets[x] = texel.level;
					}
				}
			}
		}
	}

	bool SeeThroughSearch::FadeJoined(std::vector<int>& inout_seeds, const IVec3& in_min, const IVec3& in_max, float in_maxDepth, bool in_mayBeGround, bool in_keepFacing)
	{
		// The seeds become the list of everything reached, read from the front as it grows at the back
		std::vector<int>& reached = inout_seeds;

		for (const int seed : reached)
		{
			visited[seed] = 1;
		}

		bool ends = true;
		size_t buried = 0;

		// Carried on to the end even once it is known not to end, so none of it is started from again
		for (size_t next = 0; next < reached.size(); ++next)
		{
			const int index = reached[next];
			const IVec3 cell(index % sizeX, index / strideY % sizeY, index / strideZ);

			if (cell.x == 0 || cell.z == 0 || cell.x == sizeX - 1 || cell.z == sizeZ - 1)
			{
				ends = false;
			}
			else if (cell.y > 0 && cell.y < sizeY - 1 && (solid[index - 1] & solid[index + 1] & solid[index - strideY] & solid[index + strideY] & solid[index - strideZ] & solid[index + strideZ]) != 0)
			{
				++buried;
			}

			const auto visit = [&](int in_x, int in_y, int in_z)
			{
				if (in_x < in_min.x || in_y < in_min.y || in_z < in_min.z || in_x > in_max.x || in_y > in_max.y || in_z > in_max.z)
				{
					return;
				}

				const int neighbour = CellIndex(in_x, in_y, in_z);

				// The underside of a roof is seen from inside too, but on its own it would be left hanging in the
				// air, where a wall stands on something
				const bool isStanding = in_y > 0 && solid[neighbour - strideY] != 0;

				if (visited[neighbour] != 0 || solid[neighbour] == 0 || DepthOf(in_x, in_y, in_z) > in_maxDepth || (in_keepFacing && isStanding && IsFacingSeen(in_x, in_y, in_z) && IsOuterWall(in_x, in_y, in_z) == false))
				{
					return;
				}

				visited[neighbour] = 1;
				reached.push_back(neighbour);
			};

			visit(cell.x - 1, cell.y, cell.z);
			visit(cell.x + 1, cell.y, cell.z);
			visit(cell.x, cell.y - 1, cell.z);
			visit(cell.x, cell.y + 1, cell.z);
			visit(cell.x, cell.y, cell.z - 1);
			visit(cell.x, cell.y, cell.z + 1);
		}

		// A long building can run out of the box as well, but it is a shell where the ground is solid through
		const bool isGround = reached.size() > joinedLimit || (ends == false && buried * 4 > reached.size());

		if (in_mayBeGround && isGround)
		{
			return false;
		}

		for (const int index : reached)
		{
			fadeTarget[index] = 255;
		}

		return true;
	}

	void SeeThroughSearch::FadeRoof(int in_fromY)
	{
		if (in_fromY >= sizeY)
		{
			return;
		}

		std::fill(visited.begin(), visited.end(), uint8_t{ 0 });

		// Found from right above the player, so it is only ever the building they are in. The one next door
		// stays, but for what is in front of the room
		for (int y = in_fromY; y < sizeY; ++y)
		{
			const int index = CellIndex(feet.x, y, feet.z);

			if (solid[index] != 0)
			{
				joined.assign(1, index);
				(void)FadeJoined(joined, IVec3(0, in_fromY, 0), IVec3(sizeX, sizeY, sizeZ) - 1, std::numeric_limits<float>::max(), true, true);
				return;
			}
		}
	}

	bool SeeThroughSearch::FindBlocker(const Vec3& in_from, IVec3& out_block) const
	{
		const Vec3 direction = glm::normalize(cameraPosition - in_from);

		// Finer than a block, so a corner is hardly ever stepped over
		for (float distance = 0.5f; distance < static_cast<float>(sizeX); distance += 0.25f)
		{
			const IVec3 cell(glm::floor(in_from + direction * distance));

			if (IsInside(cell) == false)
			{
				return false;
			}

			const int index = CellIndex(cell.x, cell.y, cell.z);

			if (solid[index] != 0 && fadeTarget[index] == 0)
			{
				out_block = cell;
				return true;
			}
		}

		return false;
	}

	void SeeThroughSearch::FadeWhatHides(bool in_isIndoors)
	{
		const Vec3 middle = Vec3(feet) + Vec3(0.5f, 0.0f, 0.5f);

		// Several passes, since there may be another thing behind the first
		for (int pass = 0; pass < 4; ++pass)
		{
			IVec3 chest;
			IVec3 head;

			if (FindBlocker(middle + Vec3(0.0f, 4.0f, 0.0f), chest) == false || FindBlocker(middle + Vec3(0.0f, 7.0f, 0.0f), head) == false)
			{
				wasHidden = pass > 0;
				return;
			}

			// Hidden for one search only is passing behind a post
			if (wasHidden == false)
			{
				wasHidden = true;
				return;
			}

			const float maxDepth = DepthOf(feet.x, feet.y + 4, feet.z) - 0.5f;

			std::fill(visited.begin(), visited.end(), uint8_t{ 0 });
			joined.clear();
			joined.push_back(CellIndex(chest.x, chest.y, chest.z));
			joined.push_back(CellIndex(head.x, head.y, head.z));

			IVec3 from(0, feet.y, 0);
			IVec3 to(sizeX - 1, sizeY - 1, sizeZ - 1);

			if (in_isIndoors)
			{
				// Only the wall itself and not the ones it meets, so the fade ends at the corners. The way
				// it runs is the way it is longer
				const auto measure = [&](const IVec3& in_step)
				{
					int length = 0;

					for (const int side : { -1, 1 })
					{
						for (IVec3 cell = head; IsInside(cell) && solid[CellIndex(cell.x, cell.y, cell.z)] != 0; cell += in_step * side)
						{
							++length;
						}
					}

					return length;
				};

				if (measure({ 1, 0, 0 }) >= measure({ 0, 0, 1 }))
				{
					from.z = std::max(0, std::min(chest.z, head.z) - 1);
					to.z = std::min(sizeZ - 1, std::max(chest.z, head.z) + 1);
				}
				else
				{
					from.x = std::max(0, std::min(chest.x, head.x) - 1);
					to.x = std::min(sizeX - 1, std::max(chest.x, head.x) + 1);
				}

				(void)FadeJoined(joined, from, to, maxDepth, false, false);
				continue;
			}

			// Above knee height, or the fences and flowers would join one house to the next
			constexpr int kneeHeight = 3;
			from.y = feet.y + kneeHeight;

			if (from.y < sizeY && FadeJoined(joined, from, to, maxDepth, true, false))
			{
				// Then what of it stands below that
				for (const int index : joined)
				{
					if (index / strideY % sizeY != from.y)
					{
						continue;
					}

					for (int down = 1; down <= kneeHeight; ++down)
					{
						fadeTarget[index - down * strideY] = 255;
					}
				}

				continue;
			}

			// The ground itself, such as a hillside. There is no whole thing to fade, so only what covers the
			// player and the air close around them
			constexpr int nearReach = 14;
			ClearViewMap();

			for (int z = std::max(0, feet.z - nearReach); z <= std::min(sizeZ - 1, feet.z + nearReach); ++z)
			{
				for (int y = feet.y; y < std::min(sizeY, feet.y + 10); ++y)
				{
					for (int x = std::max(0, feet.x - nearReach); x <= std::min(sizeX - 1, feet.x + nearReach); ++x)
					{
						const float distance = glm::length(Vec2(static_cast<float>(x - feet.x), static_cast<float>(z - feet.z)));
						const uint8_t level = LevelAt(distance, 5.0f, static_cast<float>(nearReach));

						if (level > 0 && visible[CellIndex(x, y, z)] >= visibleEnough)
						{
							AddToViewMap(x, y, z, level);
						}
					}
				}
			}

			FadeInFrontOfViewMap(sizeY);
			return;
		}
	}

	void SeeThroughSearch::Prepare(const world::Terrain& in_terrain, const DVec3& in_feet, const DVec3& in_camera, const CameraBasis& in_basis)
	{
		// Lifted a little so standing exactly on a block is not taken for standing in it
		const glm::i64vec3 worldFeet(
			static_cast<int64_t>(std::floor(in_feet.x / blockMetres)),
			static_cast<int64_t>(std::floor(in_feet.y / blockMetres + 0.1)),
			static_cast<int64_t>(std::floor(in_feet.z / blockMetres))
		);

		// Further on the camera's side, since a tall building hides the player from a long way off
		const Vec2 toCamera = glm::normalize(Vec2(-in_basis.forward.x, -in_basis.forward.z)) * static_cast<float>(blocksTowardsCamera);

		minBlock = {
			FloorDivide(worldFeet.x + static_cast<int64_t>(toCamera.x) - sizeX / 2 + boxStep / 2, boxStep) * boxStep,
			FloorDivide(worldFeet.y - blocksBelow, boxStep) * boxStep,
			FloorDivide(worldFeet.z + static_cast<int64_t>(toCamera.y) - sizeZ / 2 + boxStep / 2, boxStep) * boxStep,
		};

		cameraPosition = Vec3(
			static_cast<float>(in_camera.x / blockMetres - static_cast<double>(minBlock.x)),
			static_cast<float>(in_camera.y / blockMetres - static_cast<double>(minBlock.y)),
			static_cast<float>(in_camera.z / blockMetres - static_cast<double>(minBlock.z))
		);

		forward = in_basis.forward;
		right = in_basis.right;
		up = in_basis.up;
		feet = IVec3(worldFeet - minBlock);

		GatherBlocks(in_terrain);
	}

	void SeeThroughSearch::Run()
	{
		const auto start = std::chrono::steady_clock::now();
		const IVec3 eye = feet + IVec3(0, eyeHeight, 0);

		viewScale = std::max(1.0f, DepthOf(eye.x, eye.y, eye.z));

		std::fill(fadeTarget.begin(), fadeTarget.end(), uint8_t{ 0 });
		std::fill(seenTarget.begin(), seenTarget.end(), uint8_t{ 0 });

		FindCovered();
		FindVisible(eye);

		const bool isIndoors = IsIndoors(eye);
		hasCeiling = isIndoors;

		// Only from inside, so standing at a window or under an awning does not open the place up
		if (isIndoors)
		{
			ClearViewMap();
			FindSeen(eye);

			const int ceilingCell = FindCeiling(eye);

			FadeInFrontOfViewMap(feet.y + doorHeight);

			// A ceiling stays as a lid over the rooms the player is not in. A room open up to the roof has
			// none, so there it all goes from the top of a door up
			constexpr int storeyHeight = 15;

			FadeRoof(ceilingCell <= feet.y + storeyHeight ? ceilingCell + 1 : feet.y + doorHeight);

			ceiling = static_cast<float>(static_cast<double>(minBlock.y + std::min(ceilingCell, feet.y + doorHeight)) * blockMetres);
		}

		FadeWhatHides(isIndoors);

		time = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
	}

	SeeThrough::SeeThrough() :
		fade(cellCount),
		seen(cellCount),
		fadeTarget(cellCount),
		seenTarget(cellCount),
		covered(cellCount),
		cells(cellCount),
		moved(cellCount)
	{
	}

	SeeThrough::~SeeThrough()
	{
		// The search works on members, so it has to be done before they go
		if (running.valid())
		{
			running.wait();
		}
	}

	void SeeThrough::Reset()
	{
		if (hasBox == false && running.valid() == false)
		{
			return;
		}

		if (running.valid())
		{
			running.get();
		}

		std::fill(fade.begin(), fade.end(), uint8_t{ 0 });
		std::fill(seen.begin(), seen.end(), uint8_t{ 0 });
		changing.clear();

		hasBox = false;
		hasCeiling = false;
		search.wasHidden = false;
		sinceSearch = searchInterval;
		view.cells = nullptr;
	}

	void SeeThrough::Update(const world::Terrain& in_terrain, const DVec3& in_feet, const DVec3& in_camera, const CameraBasis& in_basis, float in_opacity, float in_deltaTime)
	{
		view.opacity = in_opacity;
		sinceSearch += in_deltaTime;

		if (running.valid() && running.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
		{
			running.get();
			TakeResult();
		}

		// The blocks are copied here, because the terrain may change under another thread. That is quick and
		// the rest is not
		if (running.valid() == false && sinceSearch >= searchInterval)
		{
			sinceSearch = 0.0f;
			search.Prepare(in_terrain, in_feet, in_camera, in_basis);
			running = std::async(std::launch::async, [this] { search.Run(); });
		}

		if (hasCeiling)
		{
			view.ceiling += (ceilingTarget - view.ceiling) * (1.0f - std::exp(-8.0f * in_deltaTime));
		}

		if (changing.empty())
		{
			return;
		}

		const int out = std::clamp(static_cast<int>(255.0f * in_deltaTime / fadeTime), 1, 255);
		const int back = std::clamp(static_cast<int>(255.0f * in_deltaTime / returnTime), 1, 255);

		// Only the cells still on their way, which are dropped as they arrive
		size_t kept = 0;

		for (const int index : changing)
		{
			fade[index] = static_cast<uint8_t>(fade[index] + std::clamp(fadeTarget[index] - fade[index], -back, out));
			seen[index] = static_cast<uint8_t>(seen[index] + std::clamp(seenTarget[index] - seen[index], -back, out));
			PackCell(index);

			if (fade[index] != fadeTarget[index] || seen[index] != seenTarget[index])
			{
				changing[kept++] = index;
			}
		}

		changing.resize(kept);
		++view.revision;
	}

	void SeeThrough::PackCell(int in_index)
	{
		cells[in_index] = static_cast<uint8_t>(
			(fade[in_index] >> 4)
			| ((seen[in_index] >> 5) << shader::seeThroughSeenShift)
			| (covered[in_index] << shader::seeThroughCoveredShift)
		);
	}

	void SeeThrough::TakeResult()
	{
		const bool hasMoved = hasBox == false || search.minBlock != minBlock;
		MoveBox(search.minBlock);

		fadeTarget.swap(search.fadeTarget);
		seenTarget.swap(search.seenTarget);
		covered.swap(search.covered);

		changing.clear();

		IVec3 fadedMin(sizeX, sizeY, sizeZ);
		IVec3 fadedMax(0);
		bool isAnySeen = false;
		bool isDifferent = hasMoved;

		static constexpr std::array<uint8_t, sizeX> nothing{};

		const auto isSame = [](const uint8_t* in_a, const uint8_t* in_b)
		{
			return std::memcmp(in_a, in_b, sizeX) == 0;
		};

		// A row at a time, since nearly all of them are as they were
		for (int z = 0, row = 0; z < sizeZ; ++z)
		{
			for (int y = 0; y < sizeY; ++y, row += sizeX)
			{
				// After the swap, the search holds what was covered before
				if (hasMoved || isSame(&covered[row], &search.covered[row]) == false)
				{
					isDifferent = true;

					for (int index = row; index < row + sizeX; ++index)
					{
						PackCell(index);
					}
				}

				if (isSame(&fade[row], &fadeTarget[row]) == false || isSame(&seen[row], &seenTarget[row]) == false)
				{
					for (int index = row; index < row + sizeX; ++index)
					{
						if (fade[index] != fadeTarget[index] || seen[index] != seenTarget[index])
						{
							changing.push_back(index);
						}
					}
				}

				isAnySeen = isAnySeen || isSame(&seen[row], nothing.data()) == false || isSame(&seenTarget[row], nothing.data()) == false;

				if (isSame(&fade[row], nothing.data()) && isSame(&fadeTarget[row], nothing.data()))
				{
					continue;
				}

				for (int x = 0; x < sizeX; ++x)
				{
					if ((fade[row + x] | fadeTarget[row + x]) != 0)
					{
						fadedMin = glm::min(fadedMin, IVec3(x, y, z));
						fadedMax = glm::max(fadedMax, IVec3(x, y, z) + 1);
					}
				}
			}
		}

		view.fadedMin = fadedMin;
		view.fadedMax = fadedMax;

		// Copied, since the next search will be writing its own. Kept after leaving a room, while it fades
		if (search.hasCeiling)
		{
			ceilingTarget = search.ceiling;
			view.ceiling = hasCeiling ? view.ceiling : ceilingTarget;
			hasCeiling = true;
		}

		// With nothing to see through the scene is drawn the ordinary way, which is quicker
		view.cells = isAnySeen || fadedMin.x < fadedMax.x ? cells.data() : nullptr;
		view.minBlock = minBlock;
		view.revision += isDifferent ? 1 : 0;
	}

	void SeeThrough::MoveBox(const glm::i64vec3& in_minBlock)
	{
		const glm::i64vec3 shift = in_minBlock - minBlock;
		minBlock = in_minBlock;

		if (hasBox && shift == glm::i64vec3(0))
		{
			return;
		}

		// What has already faded stays faded as the box moves under it
		const auto move = [&](std::vector<uint8_t>& inout_values)
		{
			std::fill(moved.begin(), moved.end(), uint8_t{ 0 });

			if (hasBox && std::abs(shift.x) < sizeX && std::abs(shift.y) < sizeY && std::abs(shift.z) < sizeZ)
			{
				const IVec3 by(shift);
				const int fromX = std::max(0, -by.x);
				const int count = sizeX - std::abs(by.x);

				for (int z = std::max(0, -by.z); z < std::min(sizeZ, sizeZ - by.z); ++z)
				{
					for (int y = std::max(0, -by.y); y < std::min(sizeY, sizeY - by.y); ++y)
					{
						std::memcpy(&moved[CellIndex(fromX, y, z)], &inout_values[CellIndex(fromX + by.x, y + by.y, z + by.z)], static_cast<size_t>(count));
					}
				}
			}

			inout_values.swap(moved);
		};

		move(fade);
		move(seen);
		hasBox = true;
	}

	bool SeeThrough::Raycast(const world::Terrain& in_terrain, const DVec3& in_origin, const DVec3& in_direction, double in_maxDistance, world::BlockHit& out_hit) const
	{
		const auto isFaded = [&](int64_t in_x, int64_t in_y, int64_t in_z)
		{
			const glm::i64vec3 local = glm::i64vec3(in_x, in_y, in_z) - minBlock;

			if (hasBox == false || glm::any(glm::lessThan(local, glm::i64vec3(0))) || glm::any(glm::greaterThanEqual(local, glm::i64vec3(sizeX, sizeY, sizeZ))))
			{
				return false;
			}

			return fade[CellIndex(static_cast<int>(local.x), static_cast<int>(local.y), static_cast<int>(local.z))] >= 128;
		};

		if (world::RaycastBlocks(in_terrain, in_origin, in_direction, in_maxDistance, out_hit) == false)
		{
			return false;
		}

		if (hasBox == false)
		{
			return true;
		}

		// As the scene shader does: whatever is in front of the box fades with the cell the ray enters it by
		const double length = std::sqrt(in_direction.x * in_direction.x + in_direction.y * in_direction.y + in_direction.z * in_direction.z);
		const glm::dvec3 origin(in_origin.x, in_origin.y, in_origin.z);
		const glm::dvec3 direction = glm::dvec3(in_direction.x, in_direction.y, in_direction.z) / length;
		const glm::dvec3 lower = (glm::dvec3(minBlock) * blockMetres - origin) / direction;
		const glm::dvec3 upper = (glm::dvec3(minBlock + glm::i64vec3(sizeX, sizeY, sizeZ)) * blockMetres - origin) / direction;
		const glm::dvec3 nearest = glm::min(lower, upper);
		const glm::dvec3 furthest = glm::max(lower, upper);
		const double enter = std::max(std::max(nearest.x, nearest.y), nearest.z);
		const double leave = std::min(std::min(furthest.x, furthest.y), furthest.z);

		double start = out_hit.distance;

		if (enter > out_hit.distance && enter < leave)
		{
			const glm::i64vec3 cell(glm::floor((origin + direction * (enter + 0.001)) / blockMetres));

			if (isFaded(cell.x, cell.y, cell.z) == false)
			{
				return true;
			}

			start = enter + 0.001;
		}
		else if (isFaded(out_hit.block[0], out_hit.block[1], out_hit.block[2]) == false)
		{
			return true;
		}

		const glm::dvec3 from = origin + direction * start;

		if (world::RaycastBlocks(in_terrain, { from.x, from.y, from.z }, in_direction, in_maxDistance - start, out_hit, isFaded) == false)
		{
			return false;
		}

		out_hit.distance += start;
		return true;
	}
}
