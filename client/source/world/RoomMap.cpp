#include "world/RoomMap.hpp"

#include "world/ColumnValues.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <tuple>

namespace solar::world
{
	namespace
	{
		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr int columnCount = RoomMap::columnCount;
		constexpr int blockCount = columnCount * height;

		// From one block to the next along y, x and z
		constexpr int strideX = height;
		constexpr int strideZ = height * width;

		// The box moves this many blocks at a time, so it is not moved at every step the player takes. There is less to
		// spare above and below them
		constexpr int boxStep = 16;
		constexpr int boxStepUp = 8;
		constexpr int blocksBelow = 24;

		// How many chunks the box can touch each way, and how many above it are looked at for a roof
		constexpr int copiesAcross = width / chunkBlocks + 1;
		constexpr int copiesAbove = 3;
		constexpr int copiesUp = height / chunkBlocks + 1 + copiesAbove;

		// Something this small seen from above is a pillar or a table standing in a room, and not one of its walls
		constexpr int largestIsland = 25;

		// Widths are counted in tenths of a block, straight and across a corner. Anywhere this far from a wall is
		// as wide as it gets, or a large room would fall apart into several
		constexpr int straight = 10;
		constexpr int diagonal = 14;
		constexpr int widest = 80;

		// Two places are one room if what is between them is at least this many tenths as wide as the wider one
		constexpr int joinTenths = 7;

		// Rooms are kept apart if joining them would put one over the other in this many columns, as an open
		// stairwell would two storeys
		constexpr int mostOverlap = 16;

		// The least number of columns the player can stand in that makes somewhere a room
		constexpr int fewestColumns = 40;

		// How far down into the ground somewhere has to go to count as sunken, and the most columns through the wall of a
		// building
		constexpr int sunkenDepth = 4;
		constexpr int thickestWall = 4;

		// Half as wide as the widest place that can be sunken, and the smallest room worth looking for one in, in columns
		constexpr int sunkenReach = 8;
		constexpr size_t fewestAround = 1024;

		int64_t FloorDivide(int64_t in_value, int64_t in_divisor)
		{
			const int64_t quotient = in_value / in_divisor;
			return in_value % in_divisor < 0 ? quotient - 1 : quotient;
		}

		int64_t Wrap(int64_t in_value, int64_t in_count)
		{
			return in_value - FloorDivide(in_value, in_count) * in_count;
		}

		// What something has been joined to, by what each was joined to itself
		int FindRoot(std::vector<int>& inout_parents, int in_index)
		{
			while (inout_parents[static_cast<size_t>(in_index)] != in_index)
			{
				int& parent = inout_parents[static_cast<size_t>(in_index)];

				parent = inout_parents[static_cast<size_t>(parent)];
				in_index = parent;
			}

			return in_index;
		}

		// Swaps the rows and columns of a square of bits, by swapping ever smaller corners of it
		void TurnBits(std::array<uint64_t, 64>& inout_square)
		{
			uint64_t mask = 0x00000000FFFFFFFFull;

			for (size_t half = 32; half != 0; half /= 2, mask ^= mask << half)
			{
				for (size_t row = 0; row < inout_square.size(); row = (row + half + 1) & ~half)
				{
					const uint64_t changed = ((inout_square[row] >> half) ^ inout_square[row + half]) & mask;

					inout_square[row] ^= changed << half;
					inout_square[row + half] ^= changed;
				}
			}
		}

		// Calls in_visit with where every run of bits starts and where it ends
		template <typename Visitor>
		void ForEachStretch(uint64_t in_bits, Visitor&& in_visit)
		{
			for (uint64_t left = in_bits; left != 0;)
			{
				const int from = LowestBit(left);
				const int to = from + std::countr_one(left >> from);

				in_visit(from, to);
				left &= to < height ? ~uint64_t{ 0 } << to : 0;
			}
		}

		// The first bit from in_from on that is set, or is not, or the width without one
		template <typename Row>
		int FindInRow(const Row& in_row, int in_from, bool in_isSet)
		{
			constexpr int bits = 64;

			for (int word = in_from / bits; word < static_cast<int>(in_row.size()); ++word)
			{
				uint64_t left = in_isSet ? in_row[static_cast<size_t>(word)] : ~in_row[static_cast<size_t>(word)];

				if (word == in_from / bits)
				{
					left &= ~uint64_t{ 0 } << (in_from % bits);
				}

				if (left != 0)
				{
					return word * bits + LowestBit(left);
				}
			}

			return width;
		}

		// Calls in_visit with the index of each block touching this one inside the box
		template <typename Visitor>
		void ForEachBeside(int in_block, Visitor&& in_visit)
		{
			const int y = in_block % height;
			const int x = in_block / strideX % width;
			const int z = in_block / strideZ;

			if (y > 0) { in_visit(in_block - 1); }
			if (y < height - 1) { in_visit(in_block + 1); }
			if (x > 0) { in_visit(in_block - strideX); }
			if (x < width - 1) { in_visit(in_block + strideX); }
			if (z > 0) { in_visit(in_block - strideZ); }
			if (z < width - 1) { in_visit(in_block + strideZ); }
		}

		// The bits between two others, leaving both out
		uint64_t BitsBetween(int in_low, int in_high)
		{
			return in_high - in_low < 2 ? 0 : ((uint64_t{ 1 } << (in_high - in_low - 1)) - 1) << (in_low + 1);
		}

		// Every distance there can be that is less than the widest, in order, and which of the ones before it is a step straight
		// or across a corner less, or negative
		struct Distance
		{
			int value = 0;
			int straightFrom = -1;
			int diagonalFrom = -1;
		};

		constexpr auto distances = []
		{
			std::array<Distance, widest> all{};
			size_t count = 1;

			for (int value = 1; value < widest; ++value)
			{
				Distance next = { value };

				for (size_t index = 0; index < count; ++index)
				{
					next.straightFrom = all[index].value == value - straight ? static_cast<int>(index) : next.straightFrom;
					next.diagonalFrom = all[index].value == value - diagonal ? static_cast<int>(index) : next.diagonalFrom;
				}

				if (next.straightFrom >= 0 || next.diagonalFrom >= 0)
				{
					all[count++] = next;
				}
			}

			return std::pair(all, count);
		}();

		constexpr size_t distanceCount = distances.second;
	}

	uint16_t RoomMap::FindRoom(const glm::i64vec3& in_block) const
	{
		const glm::i64vec3 local = in_block - minBlock;

		if (roomOfBlock.empty() || IsInside(local) == false)
		{
			return 0;
		}

		return roomOfBlock[static_cast<size_t>(BlockIndex(ColumnIndex(static_cast<int>(local.x), static_cast<int>(local.z)), static_cast<int>(local.y)))];
	}

	bool RoomMap::IsSolid(const glm::i64vec3& in_block) const
	{
		const glm::i64vec3 local = in_block - minBlock;

		return solid.empty() == false && IsInside(local) && ((solid[static_cast<size_t>(ColumnIndex(static_cast<int>(local.x), static_cast<int>(local.z)))] >> local.y) & 1) != 0;
	}

	RoomFinder::RoomFinder() :
		chunkCopies(static_cast<size_t>(copiesAcross) * copiesAcross * copiesUp),
		isCoveredAbove(columnCount),
		levels(height),
		nearLevels(distanceCount),
		widths(blockCount),
		narrow(columnCount),
		basinOfBlock(blockCount)
	{
	}

	void RoomFinder::Reset()
	{
		for (ChunkCopy& copy : chunkCopies)
		{
			copy.isUsed = false;
		}
	}

	bool RoomFinder::Prepare(const Terrain& in_terrain, const glm::i64vec3& in_centre)
	{
		// Only once the player has gone some way from the middle, or it would go back and forth with someone
		// standing between two of its places
		const auto moveCorner = [](int64_t in_corner, int64_t in_wanted, int in_step)
		{
			return std::abs(in_corner - in_wanted) < in_step ? in_corner : FloorDivide(in_wanted + in_step / 2, in_step) * in_step;
		};

		const glm::i64vec3 corner = {
			moveCorner(map.minBlock.x, in_centre.x - width / 2, boxStep),
			moveCorner(map.minBlock.y, in_centre.y - blocksBelow, boxStepUp),
			moveCorner(map.minBlock.z, in_centre.z - width / 2, boxStep),
		};

		for (int64_t z = FloorDivide(corner.z, chunkBlocks); z * chunkBlocks < corner.z + width; ++z)
		{
			for (int64_t y = FloorDivide(corner.y, chunkBlocks); y * chunkBlocks < corner.y + height; ++y)
			{
				for (int64_t x = FloorDivide(corner.x, chunkBlocks); x * chunkBlocks < corner.x + width; ++x)
				{
					if (in_terrain.HasChunk({ x, y, z }) == false)
					{
						return false;
					}
				}
			}
		}

		bool isNew = corner != map.minBlock || map.solid.empty();
		map.minBlock = corner;

		const glm::i64vec3 end = corner + glm::i64vec3(width, height + copiesAbove * chunkBlocks, width);

		for (int64_t z = FloorDivide(corner.z, chunkBlocks); z * chunkBlocks < end.z; ++z)
		{
			for (int64_t y = FloorDivide(corner.y, chunkBlocks); y * chunkBlocks < end.y; ++y)
			{
				for (int64_t x = FloorDivide(corner.x, chunkBlocks); x * chunkBlocks < end.x; ++x)
				{
					const ChunkCoord coord = { x, y, z };
					const Chunk* const chunk = in_terrain.FindChunk(coord);
					const uint64_t revision = chunk != nullptr ? chunk->revision : 0;

					ChunkCopy& copy = chunkCopies[static_cast<size_t>((Wrap(z, copiesAcross) * copiesUp + Wrap(y, copiesUp)) * copiesAcross + Wrap(x, copiesAcross))];

					if (copy.isUsed && copy.coord == coord && copy.revision == revision)
					{
						continue;
					}

					copy.isUsed = true;
					copy.coord = coord;
					copy.revision = revision;
					copy.columns.fill(0);
					isNew = true;

					// A missing chunk is all air. A row along x at a time, which is how the blocks are kept
					for (int row = 0; chunk != nullptr && row < chunkBlocks * chunkBlocks; ++row)
					{
						const BlockEntry* const blocks = chunk->blocks.data() + row * chunkBlocks;
						uint32_t* const columns = copy.columns.data() + row / chunkBlocks * chunkBlocks;
						const int up = row % chunkBlocks;

						for (int along = 0; along < chunkBlocks; ++along)
						{
							columns[along] |= (BlockTypeOf(blocks[along]) != airBlock ? 1u : 0u) << up;
						}
					}
				}
			}
		}

		return isNew;
	}

	void RoomFinder::Run()
	{
		GatherBlocks();
		FindWidths();
		FindBasins();
		MeasureBasins();
		FindOpenings();
		JoinBasins();
		AbsorbSmall();
		JoinOpenTops();
		NameRooms();
		SplitSunken();
	}

	void RoomFinder::GatherBlocks()
	{
		map.solid.assign(columnCount, 0);
		std::fill(isCoveredAbove.begin(), isCoveredAbove.end(), uint8_t{ 0 });

		for (const ChunkCopy& copy : chunkCopies)
		{
			if (copy.isUsed == false)
			{
				continue;
			}

			const glm::i64vec3 corner = glm::i64vec3(copy.coord.x, copy.coord.y, copy.coord.z) * static_cast<int64_t>(chunkBlocks) - map.minBlock;

			// One left over from where the box was before
			if (corner.x <= -chunkBlocks || corner.z <= -chunkBlocks || corner.y <= -chunkBlocks || corner.x >= width || corner.z >= width || corner.y >= height + copiesAbove * chunkBlocks)
			{
				continue;
			}

			const int fromX = std::max(-static_cast<int>(corner.x), 0);
			const int fromZ = std::max(-static_cast<int>(corner.z), 0);
			const int toX = std::min(width - static_cast<int>(corner.x), chunkBlocks);
			const int toZ = std::min(width - static_cast<int>(corner.z), chunkBlocks);
			const int up = static_cast<int>(corner.y);

			for (int z = fromZ; z < toZ; ++z)
			{
				for (int x = fromX; x < toX; ++x)
				{
					const uint64_t blocks = copy.columns[static_cast<size_t>(z * chunkBlocks + x)];
					const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(static_cast<int>(corner.x) + x, static_cast<int>(corner.z) + z));

					if (up < 0)
					{
						map.solid[column] |= blocks >> -up;
					}
					else if (up < height)
					{
						map.solid[column] |= blocks << up;
					}

					// Whatever of it is past the top
					if (up >= height || (up > height - chunkBlocks && (blocks >> (height - up)) != 0))
					{
						isCoveredAbove[column] |= blocks != 0 ? 1 : 0;
					}
				}
			}
		}
	}

	void RoomFinder::FindLevels()
	{
		for (int z = 0; z < width; ++z)
		{
			for (int word = 0; word < levelWords; ++word)
			{
				std::array<uint64_t, bitsPerWord> square;
				std::copy_n(map.solid.begin() + RoomMap::ColumnIndex(word * bitsPerWord, z), bitsPerWord, square.begin());

				TurnBits(square);

				for (size_t y = 0; y < levels.size(); ++y)
				{
					levels[y][static_cast<size_t>(z)][static_cast<size_t>(word)] = square[y];
				}
			}
		}
	}

	void RoomFinder::RemoveIslands(Level& inout_level)
	{
		stretches.clear();
		stretchParents.clear();

		size_t lastRow = 0;

		for (int z = 0; z < width; ++z)
		{
			const LevelRow& row = inout_level[static_cast<size_t>(z)];
			const size_t thisRow = stretches.size();
			size_t beside = lastRow;

			for (int from = FindInRow(row, 0, true); from < width;)
			{
				const int to = FindInRow(row, from, false);
				const int index = static_cast<int>(stretches.size());

				// One at the edge of the box could be the end of something larger
				stretches.push_back({ from, to, z, to - from, from == 0 || to == width || z == 0 || z == width - 1 });
				stretchParents.push_back(index);

				// The ones in the row before that touch it, corners too. The last of them may touch the next one here as well
				while (beside < thisRow && stretches[beside].to < from)
				{
					++beside;
				}

				for (size_t other = beside; other < thisRow && stretches[other].from <= to; ++other)
				{
					const int mine = FindRoot(stretchParents, index);
					const int theirs = FindRoot(stretchParents, static_cast<int>(other));

					if (mine != theirs)
					{
						Stretch& kept = stretches[static_cast<size_t>(theirs)];
						const Stretch& joined = stretches[static_cast<size_t>(mine)];

						kept.size += joined.size;
						kept.reachesEdge = kept.reachesEdge || joined.reachesEdge;
						stretchParents[static_cast<size_t>(mine)] = theirs;
					}
				}

				from = FindInRow(row, to, true);
			}

			lastRow = thisRow;
		}

		for (size_t index = 0; index < stretches.size(); ++index)
		{
			const Stretch& whole = stretches[static_cast<size_t>(FindRoot(stretchParents, static_cast<int>(index)))];

			if (whole.reachesEdge || whole.size > largestIsland)
			{
				continue;
			}

			for (int x = stretches[index].from; x < stretches[index].to; ++x)
			{
				inout_level[static_cast<size_t>(stretches[index].z)][static_cast<size_t>(x / bitsPerWord)] &= ~(uint64_t{ 1 } << (x % bitsPerWord));
			}
		}
	}

	// Everything within each distance in turn, from everything within the ones a step less. That goes a whole row of bits at a
	// time, which is much faster than looking at one block after another
	void RoomFinder::MeasureLevel(Level& inout_level, int in_y)
	{
		std::vector<Level>& within = nearLevels;
		within[0] = inout_level;

		// The row with every bit moved one along each way
		const auto widen = [](const LevelRow& in_row, size_t in_word)
		{
			const uint64_t before = in_word > 0 ? in_row[in_word - 1] >> (bitsPerWord - 1) : 0;
			const uint64_t after = in_word + 1 < in_row.size() ? in_row[in_word + 1] << (bitsPerWord - 1) : 0;

			return in_row[in_word] << 1 | in_row[in_word] >> 1 | before | after;
		};

		static constexpr LevelRow outside{};

		for (size_t index = 1; index < distanceCount; ++index)
		{
			const Distance& distance = distances.first[index];
			const Level& last = within[index - 1];
			Level& now = within[index];

			for (size_t z = 0; z < now.size(); ++z)
			{
				// There may be anything beyond the box, so its edge is not a wall
				const auto rowOf = [&](const Level& in_level, bool in_isAfter) -> const LevelRow&
				{
					return in_isAfter ? (z + 1 < now.size() ? in_level[z + 1] : outside) : (z > 0 ? in_level[z - 1] : outside);
				};

				for (size_t word = 0; word < now[z].size(); ++word)
				{
					uint64_t near = last[z][word];

					if (distance.straightFrom >= 0)
					{
						const Level& from = within[static_cast<size_t>(distance.straightFrom)];
						near |= rowOf(from, false)[word] | rowOf(from, true)[word] | widen(from[z], word);
					}

					if (distance.diagonalFrom >= 0)
					{
						const Level& from = within[static_cast<size_t>(distance.diagonalFrom)];
						near |= widen(rowOf(from, false), word) | widen(rowOf(from, true), word);
					}

					now[z][word] = near;

					for (uint64_t left = near & ~last[z][word]; left != 0; left &= left - 1)
					{
						const int x = static_cast<int>(word) * bitsPerWord + LowestBit(left);
						widths[static_cast<size_t>(RoomMap::BlockIndex(RoomMap::ColumnIndex(x, static_cast<int>(z)), in_y))] = static_cast<uint8_t>(distance.value);
					}
				}
			}
		}

		inout_level = within[distanceCount - 1];
	}

	void RoomFinder::FindWidths()
	{
		std::fill(widths.begin(), widths.end(), static_cast<uint8_t>(widest));

		FindLevels();

		for (size_t y = 0; y < levels.size(); ++y)
		{
			RemoveIslands(levels[y]);

			// Whatever is on it was taken off
			if (stretches.empty() == false)
			{
				MeasureLevel(levels[y], static_cast<int>(y));
			}
		}

		// Each level is now everything near a wall, and goes back to being columns
		for (int z = 0; z < width; ++z)
		{
			for (int word = 0; word < levelWords; ++word)
			{
				std::array<uint64_t, bitsPerWord> square;

				for (size_t y = 0; y < levels.size(); ++y)
				{
					square[y] = levels[y][static_cast<size_t>(z)][static_cast<size_t>(word)];
				}

				TurnBits(square);
				std::copy(square.begin(), square.end(), narrow.begin() + RoomMap::ColumnIndex(word * bitsPerWord, z));
			}
		}

		// What was not a wall is not somewhere to be either
		for (int column = 0; column < columnCount; ++column)
		{
			const uint64_t solid = map.solid[static_cast<size_t>(column)];

			narrow[static_cast<size_t>(column)] &= ~solid;

			ForEachStretch(solid, [&](int in_from, int in_to)
			{
				std::fill(widths.begin() + RoomMap::BlockIndex(column, in_from), widths.begin() + RoomMap::BlockIndex(column, in_to), uint8_t{ 0 });
			});
		}
	}

	// Most of the air is as wide as it gets, so that goes by runs of it in a column rather than by block
	void RoomFinder::FindWidestBasins()
	{
		stretches.clear();
		stretchParents.clear();
		firstStretches.resize(columnCount + 1);

		for (int column = 0; column < columnCount; ++column)
		{
			const size_t index = static_cast<size_t>(column);

			firstStretches[index] = static_cast<int>(stretches.size());

			ForEachStretch(~map.solid[index] & ~narrow[index], [&](int in_from, int in_to)
			{
				stretchParents.push_back(static_cast<int>(stretches.size()));
				stretches.push_back({ in_from, in_to, column });
			});

			// The lowest is the root, so they are in order of the first block of each
			for (const int beside : { column % width > 0 ? column - 1 : -1, column - width })
			{
				if (beside < 0)
				{
					continue;
				}

				int mine = firstStretches[index];
				int theirs = firstStretches[static_cast<size_t>(beside)];
				const int mineEnd = static_cast<int>(stretches.size());
				const int theirsEnd = firstStretches[static_cast<size_t>(beside) + 1];

				while (mine < mineEnd && theirs < theirsEnd)
				{
					const Stretch& a = stretches[static_cast<size_t>(mine)];
					const Stretch& b = stretches[static_cast<size_t>(theirs)];

					if (a.from < b.to && b.from < a.to)
					{
						const int rootA = FindRoot(stretchParents, mine);
						const int rootB = FindRoot(stretchParents, theirs);

						stretchParents[static_cast<size_t>(std::max(rootA, rootB))] = std::min(rootA, rootB);
					}

					(a.to < b.to ? mine : theirs) += 1;
				}
			}

			firstStretches[index + 1] = static_cast<int>(stretches.size());
		}

		for (int index = 0; index < static_cast<int>(stretches.size()); ++index)
		{
			Stretch& stretch = stretches[static_cast<size_t>(index)];
			const int root = FindRoot(stretchParents, index);

			if (root == index)
			{
				stretch.size = static_cast<int>(parents.size());
				parents.push_back(stretch.size);
				peaks.push_back(widest);
			}

			std::fill_n(basinOfBlock.begin() + RoomMap::BlockIndex(stretch.z, stretch.from), stretch.to - stretch.from, stretches[static_cast<size_t>(root)].size);
		}
	}

	void RoomFinder::FindBasins()
	{
		std::fill(basinOfBlock.begin(), basinOfBlock.end(), -1);
		parents.clear();
		peaks.clear();

		FindWidestBasins();

		// The rest of the air in order of how wide it is there, the widest first
		const auto forEachNarrow = [&](auto&& in_visit)
		{
			for (int column = 0; column < columnCount; ++column)
			{
				for (uint64_t left = narrow[static_cast<size_t>(column)]; left != 0; left &= left - 1)
				{
					in_visit(RoomMap::BlockIndex(column, LowestBit(left)));
				}
			}
		};

		std::array<int, widest + 2> starts{};

		forEachNarrow([&](int in_block)
		{
			++starts[static_cast<size_t>(widest - widths[static_cast<size_t>(in_block)] + 1)];
		});

		for (size_t index = 1; index < starts.size(); ++index)
		{
			starts[index] += starts[index - 1];
		}

		const int airCount = starts[widest];
		byWidth.resize(static_cast<size_t>(airCount));

		std::array<int, widest + 2> next = starts;

		forEachNarrow([&](int in_block)
		{
			byWidth[static_cast<size_t>(next[static_cast<size_t>(widest - widths[static_cast<size_t>(in_block)])]++)] = in_block;
		});

		for (int from = 0; from < airCount;)
		{
			const int levelWidthHere = widths[static_cast<size_t>(byWidth[static_cast<size_t>(from)])];
			const int to = starts[static_cast<size_t>(widest - levelWidthHere + 1)];

			const auto spread = [&](int in_basin, int in_beside)
			{
				if (widths[static_cast<size_t>(in_beside)] == levelWidthHere && basinOfBlock[static_cast<size_t>(in_beside)] < 0)
				{
					basinOfBlock[static_cast<size_t>(in_beside)] = in_basin;
					frontier.push_back(in_beside);
				}
			};

			// First whatever touches somewhere wider, all of it at once, so two rooms meet halfway between them
			// rather than wherever the order they were looked at in puts it
			frontier.clear();
			frontierBasins.clear();

			for (int index = from; index < to; ++index)
			{
				const int block = byWidth[static_cast<size_t>(index)];
				int basin = -1;
				int widestBeside = 0;

				ForEachBeside(block, [&](int in_beside)
				{
					if (basinOfBlock[static_cast<size_t>(in_beside)] >= 0 && widths[static_cast<size_t>(in_beside)] > widestBeside)
					{
						basin = basinOfBlock[static_cast<size_t>(in_beside)];
						widestBeside = widths[static_cast<size_t>(in_beside)];
					}
				});

				if (basin >= 0)
				{
					frontier.push_back(block);
					frontierBasins.push_back(basin);
				}
			}

			for (size_t index = 0; index < frontierBasins.size(); ++index)
			{
				basinOfBlock[static_cast<size_t>(frontier[index])] = frontierBasins[index];
			}

			for (size_t index = 0; index < frontier.size(); ++index)
			{
				const int basin = basinOfBlock[static_cast<size_t>(frontier[index])];
				ForEachBeside(frontier[index], [&](int in_beside)
				{
					spread(basin, in_beside);
				});
			}

			// Whatever is left is as wide as anything near it, so it starts a room of its own
			for (int index = from; index < to; ++index)
			{
				const int block = byWidth[static_cast<size_t>(index)];

				if (basinOfBlock[static_cast<size_t>(block)] >= 0)
				{
					continue;
				}

				const int basin = static_cast<int>(parents.size());
				parents.push_back(basin);
				peaks.push_back(levelWidthHere);

				frontier.clear();
				frontier.push_back(block);
				basinOfBlock[static_cast<size_t>(block)] = basin;

				for (size_t reached = 0; reached < frontier.size(); ++reached)
				{
					ForEachBeside(frontier[reached], [&](int in_beside)
					{
						spread(basin, in_beside);
					});
				}
			}

			from = to;
		}
	}

	void RoomFinder::MeasureBasins()
	{
		basinBlocks.resize(parents.size());

		for (std::vector<ColumnBlocks>& blocks : basinBlocks)
		{
			blocks.clear();
		}

		for (int column = 0; column < columnCount; ++column)
		{
			for (int y = 0; y < height; ++y)
			{
				const int basin = basinOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, y))];

				if (basin < 0)
				{
					continue;
				}

				std::vector<ColumnBlocks>& blocks = basinBlocks[static_cast<size_t>(basin)];

				if (blocks.empty() || blocks.back().first != column)
				{
					blocks.emplace_back(column, 0);
				}

				blocks.back().second |= uint64_t{ 1 } << y;
			}
		}
	}

	void RoomFinder::FindOpenings()
	{
		openings.clear();

		const auto look = [&](int in_block, int in_beside)
		{
			const int from = basinOfBlock[static_cast<size_t>(in_block)];
			const int to = basinOfBlock[static_cast<size_t>(in_beside)];

			if (from == to || from < 0 || to < 0)
			{
				return;
			}

			const Opening opening = { std::min(from, to), std::max(from, to), std::min(widths[static_cast<size_t>(in_block)], widths[static_cast<size_t>(in_beside)]) };

			// The one before is nearly always between the same two
			if (openings.empty() == false && openings.back().from == opening.from && openings.back().to == opening.to)
			{
				openings.back().width = std::max(openings.back().width, opening.width);
				return;
			}

			openings.push_back(opening);
		};

		for (int block = 0; block < blockCount; ++block)
		{
			if (basinOfBlock[static_cast<size_t>(block)] < 0)
			{
				continue;
			}

			if (block % height < height - 1) { look(block, block + 1); }
			if (block / strideX % width < width - 1) { look(block, block + strideX); }
			if (block / strideZ < width - 1) { look(block, block + strideZ); }
		}

		// One for each pair, the widest first
		std::sort(openings.begin(), openings.end(), [](const Opening& in_a, const Opening& in_b)
		{
			return std::tie(in_a.from, in_a.to, in_b.width) < std::tie(in_b.from, in_b.to, in_a.width);
		});

		const auto last = std::unique(openings.begin(), openings.end(), [](const Opening& in_a, const Opening& in_b)
		{
			return in_a.from == in_b.from && in_a.to == in_b.to;
		});

		openings.erase(last, openings.end());

		std::stable_sort(openings.begin(), openings.end(), [](const Opening& in_a, const Opening& in_b)
		{
			return in_a.width > in_b.width;
		});
	}

	void RoomFinder::Join(int in_root, int in_other)
	{
		std::vector<ColumnBlocks>& mine = basinBlocks[static_cast<size_t>(in_root)];
		std::vector<ColumnBlocks>& theirs = basinBlocks[static_cast<size_t>(in_other)];

		std::vector<ColumnBlocks> joined;
		joined.reserve(mine.size() + theirs.size());

		auto a = mine.cbegin();
		auto b = theirs.cbegin();

		while (a != mine.cend() || b != theirs.cend())
		{
			if (b == theirs.cend() || (a != mine.cend() && a->first < b->first))
			{
				joined.push_back(*a++);
			}
			else if (a == mine.cend() || b->first < a->first)
			{
				joined.push_back(*b++);
			}
			else
			{
				joined.emplace_back(a->first, a->second | b->second);
				++a;
				++b;
			}
		}

		mine = std::move(joined);
		theirs = {};

		parents[static_cast<size_t>(in_other)] = in_root;
		peaks[static_cast<size_t>(in_root)] = std::max(peaks[static_cast<size_t>(in_root)], peaks[static_cast<size_t>(in_other)]);
	}

	void RoomFinder::JoinBasins()
	{
		// In how many columns one of them would be over the other, with a floor in between
		const auto countOverlap = [&](int in_a, int in_b)
		{
			const std::vector<ColumnBlocks>& mine = basinBlocks[static_cast<size_t>(in_a)];
			const std::vector<ColumnBlocks>& theirs = basinBlocks[static_cast<size_t>(in_b)];

			int count = 0;
			auto b = theirs.cbegin();

			for (const auto& [column, blocks] : mine)
			{
				while (b != theirs.cend() && b->first < column)
				{
					++b;
				}

				if (b == theirs.cend())
				{
					break;
				}

				if (b->first != column)
				{
					continue;
				}

				const uint64_t lower = LowestBit(blocks) < LowestBit(b->second) ? blocks : b->second;
				const uint64_t upper = lower == blocks ? b->second : blocks;

				count += (map.solid[static_cast<size_t>(column)] & BitsBetween(HighestBit(lower), LowestBit(upper))) != 0 ? 1 : 0;
			}

			return count;
		};

		for (const Opening& opening : openings)
		{
			const int a = FindRoot(parents, opening.from);
			const int b = FindRoot(parents, opening.to);

			if (a == b || opening.width * 10 < joinTenths * std::max(peaks[static_cast<size_t>(a)], peaks[static_cast<size_t>(b)]))
			{
				continue;
			}

			if (countOverlap(a, b) > mostOverlap)
			{
				continue;
			}

			Join(std::min(a, b), std::max(a, b));
		}
	}

	// Somewhere with hardly any room to stand is part of whatever it opens onto the most
	void RoomFinder::AbsorbSmall()
	{
		std::vector<std::pair<int, int>> small;

		constexpr int mostPasses = 4;

		for (int pass = 0; pass < mostPasses; ++pass)
		{
			small.clear();

			for (int basin = 0; basin < static_cast<int>(parents.size()); ++basin)
			{
				if (parents[static_cast<size_t>(basin)] != basin)
				{
					continue;
				}

				int standing = 0;

				for (const auto& [column, blocks] : basinBlocks[static_cast<size_t>(basin)])
				{
					standing += FindHeadroom(blocks) != 0 ? 1 : 0;
				}

				if (standing < fewestColumns)
				{
					small.emplace_back(standing, basin);
				}
			}

			std::sort(small.begin(), small.end());
			std::vector<uint8_t> isSmall(parents.size());

			for (const auto& [standing, basin] : small)
			{
				isSmall[static_cast<size_t>(basin)] = 1;
			}

			bool hasJoined = false;

			// The widest openings come first, so the first one that leaves a small place is where it goes
			for (const Opening& opening : openings)
			{
				const int a = FindRoot(parents, opening.from);
				const int b = FindRoot(parents, opening.to);

				if (a == b || (isSmall[static_cast<size_t>(a)] == 0 && isSmall[static_cast<size_t>(b)] == 0))
				{
					continue;
				}

				const int kept = isSmall[static_cast<size_t>(a)] == 0 ? a : (isSmall[static_cast<size_t>(b)] == 0 ? b : std::min(a, b));
				const int other = kept == a ? b : a;

				Join(kept, other);
				hasJoined = true;
			}

			if (hasJoined == false)
			{
				break;
			}
		}
	}

	// Somewhere with no ceiling of its own, such as an alley or a walled garden, is part of the space above it
	void RoomFinder::JoinOpenTops()
	{
		std::vector<int> above;

		constexpr int mostPasses = 3;

		for (int pass = 0; pass < mostPasses; ++pass)
		{
			bool hasJoined = false;

			for (int basin = 0; basin < static_cast<int>(parents.size()); ++basin)
			{
				if (parents[static_cast<size_t>(basin)] != basin)
				{
					continue;
				}

				above.clear();

				for (const auto& [column, blocks] : basinBlocks[static_cast<size_t>(basin)])
				{
					const int top = HighestBit(blocks) + 1;
					const int over = top < height ? basinOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, top))] : -1;

					if (over >= 0)
					{
						above.push_back(FindRoot(parents, over));
					}
				}

				if (above.size() * 2 <= basinBlocks[static_cast<size_t>(basin)].size())
				{
					continue;
				}

				std::sort(above.begin(), above.end());

				int most = -1;
				ptrdiff_t mostCount = 0;

				for (auto from = above.cbegin(); from != above.cend();)
				{
					const auto to = std::upper_bound(from, above.cend(), *from);

					if (to - from > mostCount)
					{
						most = *from;
						mostCount = to - from;
					}

					from = to;
				}

				Join(most, basin);
				hasJoined = true;
			}

			if (hasJoined == false)
			{
				break;
			}
		}
	}

	void RoomFinder::NameRooms()
	{
		map.rooms.assign(1, {});
		map.roomOfBlock.assign(blockCount, 0);

		for (int basin = 0; basin < static_cast<int>(parents.size()) && map.rooms.size() < 0xFFFF; ++basin)
		{
			std::vector<ColumnBlocks>& columns = basinBlocks[static_cast<size_t>(basin)];

			if (parents[static_cast<size_t>(basin)] != basin || columns.empty())
			{
				continue;
			}

			const uint16_t name = static_cast<uint16_t>(map.rooms.size());
			int openCount = 0;

			for (const auto& [column, blocks] : columns)
			{
				for (uint64_t left = blocks; left != 0; left &= left - 1)
				{
					map.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, LowestBit(left)))] = name;
				}

				const int top = HighestBit(blocks);
				const bool isCovered = isCoveredAbove[static_cast<size_t>(column)] != 0 || (top < height - 1 && (map.solid[static_cast<size_t>(column)] >> (top + 1)) != 0);

				openCount += isCovered ? 0 : 1;
			}

			const bool isOpen = openCount * 2 > static_cast<int>(columns.size());
			map.rooms.push_back({ std::move(columns), isOpen });
		}
	}

	// Steps down to a cellar and the like are open at the top, so they are found as part of whatever is above. They are
	// somewhere of their own, as the ground round them would hide whoever is in there
	void RoomFinder::SplitSunken()
	{
		const size_t roomCount = map.rooms.size();

		std::vector<int> floors(columnCount);
		std::vector<int> around;
		std::vector<uint64_t> air(columnCount);
		std::vector<uint8_t> isFound(columnCount);
		std::vector<int> part;

		// How many columns beside one are solid in a row, at some height
		const auto measureWall = [&](int in_column, int in_y, int in_alongX, int in_alongZ)
		{
			for (int step = 1; step <= thickestWall + 1; ++step)
			{
				const int x = in_column % width + in_alongX * step;
				const int z = in_column / width + in_alongZ * step;

				if (x < 0 || z < 0 || x >= width || z >= width || in_y >= height || ((map.solid[static_cast<size_t>(RoomMap::ColumnIndex(x, z))] >> in_y) & 1) == 0)
				{
					return step - 1;
				}
			}

			return thickestWall + 1;
		};

		for (size_t name = 1; name < roomCount && map.rooms.size() < 0xFFFF; ++name)
		{
			if (map.rooms[name].columns.size() < fewestAround)
			{
				continue;
			}

			std::fill(floors.begin(), floors.end(), noValue);
			std::fill(air.begin(), air.end(), uint64_t{ 0 });

			for (const auto& [column, blocks] : map.rooms[name].columns)
			{
				floors[static_cast<size_t>(column)] = LowestBit(blocks);
				air[static_cast<size_t>(column)] = blocks;
			}

			// The level of what is around anywhere narrow
			around = floors;
			SpreadHighest(around, sunkenReach, true);
			SpreadLowest(around, sunkenReach);

			std::fill(isFound.begin(), isFound.end(), uint8_t{ 0 });
			bool hasSplit = false;

			for (int first = 0; first < columnCount; ++first)
			{
				const auto isBelow = [&](int in_column)
				{
					return floors[static_cast<size_t>(in_column)] != noValue && around[static_cast<size_t>(in_column)] > floors[static_cast<size_t>(in_column)];
				};

				if (isFound[static_cast<size_t>(first)] != 0 || isBelow(first) == false)
				{
					continue;
				}

				part.assign(1, first);
				isFound[static_cast<size_t>(first)] = 1;

				int deepest = 0;
				int walls = 0;
				int ground = 0;

				for (size_t next = 0; next < part.size(); ++next)
				{
					const int column = part[next];
					const int from = floors[static_cast<size_t>(column)];

					deepest = std::max(deepest, around[static_cast<size_t>(column)] - from);

					for (const auto& [alongX, alongZ] : { std::pair(-1, 0), std::pair(1, 0), std::pair(0, -1), std::pair(0, 1) })
					{
						const int thickness = measureWall(column, from + sunkenDepth, alongX, alongZ);
						walls += thickness > 0 ? 1 : 0;
						ground += thickness > thickestWall ? 1 : 0;

						const int x = column % width + alongX;
						const int z = column / width + alongZ;

						if (x < 0 || z < 0 || x >= width || z >= width)
						{
							continue;
						}

						const int beside = RoomMap::ColumnIndex(x, z);

						if (isFound[static_cast<size_t>(beside)] == 0 && isBelow(beside))
						{
							isFound[static_cast<size_t>(beside)] = 1;
							part.push_back(beside);
						}
					}
				}

				// Between buildings it is their walls that are around it, and those are thin
				if (part.size() < static_cast<size_t>(fewestColumns) || deepest <= sunkenDepth || ground * 2 <= walls)
				{
					continue;
				}

				std::sort(part.begin(), part.end());

				const uint16_t newName = static_cast<uint16_t>(map.rooms.size());
				RoomMap::Room sunken;
				sunken.isOpen = map.rooms[name].isOpen;
				sunken.isSunken = true;

				for (const int column : part)
				{
					uint64_t& left = air[static_cast<size_t>(column)];
					const uint64_t below = left & ~(~uint64_t{ 0 } << around[static_cast<size_t>(column)]);

					sunken.columns.emplace_back(column, below);
					left &= ~below;

					for (uint64_t blocks = below; blocks != 0; blocks &= blocks - 1)
					{
						map.roomOfBlock[static_cast<size_t>(RoomMap::BlockIndex(column, LowestBit(blocks)))] = newName;
					}
				}

				map.rooms.push_back(std::move(sunken));
				hasSplit = true;
			}

			if (hasSplit)
			{
				std::erase_if(map.rooms[name].columns, [&](ColumnBlocks& inout_blocks)
				{
					inout_blocks.second = air[static_cast<size_t>(inout_blocks.first)];
					return inout_blocks.second == 0;
				});
			}
		}
	}
}
