#pragma once

#include "solar/core/Math.hpp"
#include "solar/world/Block.hpp"

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace solar::world
{
	class Terrain;

	// The rooms in a box of blocks. A room is somewhere wide enough to be in, and it ends where the way out of it
	// narrows, so a doorway, a stairwell and the mouth of a tunnel all divide one from the next. Nothing here asks
	// whether it is indoors or how deep it is: outside is only the largest room, and the only one open to the sky.
	//
	// It is worked out from the blocks alone, so the same blocks always make the same rooms, wherever the box is
	struct RoomMap
	{
		// Blocks along x and z, and blocks up. A column's blocks are the bits of one number, lowest first
		static constexpr int width = 256;
		static constexpr int height = 64;
		static constexpr int columnCount = width * width;

		static_assert(height == 64, "A column has to fit in one number");

		// The blocks something has in one column
		using ColumnBlocks = std::pair<int, uint64_t>;

		struct Room
		{
			// Every column it has any air in, in order
			std::vector<ColumnBlocks> columns;

			// Nothing is over most of it, up to the top of the loaded world
			bool isOpen = false;

			// It is narrow and open at the top with the ground all round it, as in a trench or steps down to a cellar
			bool isSunken = false;

			// Whether something has to go for whoever is in it to be seen
			bool IsHidden() const { return isOpen == false || isSunken; }
		};

		// The lowest corner, in world blocks
		glm::i64vec3 minBlock = { 0, 0, 0 };

		// By column, x fastest
		std::vector<uint64_t> solid;

		// By block, going up a column first. An index into rooms, where 0 is solid or too small to be anywhere
		std::vector<uint16_t> roomOfBlock;
		std::vector<Room> rooms;

		static constexpr int ColumnIndex(int in_x, int in_z) { return in_z * width + in_x; }
		static constexpr int BlockIndex(int in_column, int in_y) { return in_column * height + in_y; }

		static bool IsInside(const glm::i64vec3& in_local)
		{
			return in_local.x >= 0 && in_local.y >= 0 && in_local.z >= 0 && in_local.x < width && in_local.y < height && in_local.z < width;
		}

		// The room a world block is in, or 0
		uint16_t FindRoom(const glm::i64vec3& in_block) const;

		// Whether a world block is solid. False outside the box
		bool IsSolid(const glm::i64vec3& in_block) const;
	};

	// Works out the rooms around a point. Prepare copies in the blocks it needs, so Run can be on another thread
	class RoomFinder
	{
	public:
		RoomFinder();

		// Moves the box to be around in_centre, a world block. False if nothing has changed since the last run, or some of the
		// blocks are still on their way, as a house without its roof would be taken for somewhere open
		[[nodiscard]] bool Prepare(const Terrain& in_terrain, const glm::i64vec3& in_centre);
		void Run();

		// Forgets the blocks, so the next Prepare reads them all again
		void Reset();

		RoomMap map;

	private:
		// A chunk's solid blocks as columns of bits, kept so a chunk is only read again once it has changed
		struct ChunkCopy
		{
			ChunkCoord coord;
			uint64_t revision = 0;
			bool isUsed = false;
			std::array<uint32_t, static_cast<size_t>(chunkBlocks) * chunkBlocks> columns{};
		};

		using ColumnBlocks = RoomMap::ColumnBlocks;

		void GatherBlocks();

		// All the blocks at one height, as rows of bits along x
		static constexpr int bitsPerWord = 64;
		static constexpr int levelWords = RoomMap::width / bitsPerWord;

		using LevelRow = std::array<uint64_t, levelWords>;
		using Level = std::array<LevelRow, RoomMap::width>;

		static_assert(RoomMap::width % bitsPerWord == 0, "A row has to fill its numbers");

		// How far every block of air is from the nearest wall, on its own level
		void FindWidths();
		void FindLevels();
		void RemoveIslands(Level& inout_level);
		void MeasureLevel(Level& inout_level, int in_y);

		// Grows rooms outwards from the widest places, then joins those with nothing narrow between them
		void FindBasins();
		void FindWidestBasins();
		void MeasureBasins();
		void FindOpenings();
		void JoinBasins();
		void AbsorbSmall();
		void JoinOpenTops();
		void NameRooms();
		void SplitSunken();

		void Join(int in_root, int in_other);

		std::vector<ChunkCopy> chunkCopies;

		// Columns with something solid above the box
		std::vector<uint8_t> isCoveredAbove;

		// The walls by level, and what is within each distance of those of one
		std::vector<Level> levels;
		std::vector<Level> nearLevels;

		// Blocks next to each other in a row of a level, or in a column, where z is which of those it is. The first of those
		// joined together also has what they are as a whole
		struct Stretch
		{
			int from = 0;
			int to = 0;
			int z = 0;
			int size = 0;
			bool reachesEdge = false;
		};

		std::vector<Stretch> stretches;
		std::vector<int> stretchParents;
		std::vector<int> firstStretches;

		// By block. A wall is 0, and tenths of a block from there
		std::vector<uint8_t> widths;

		// The air of each column that is not as wide as it gets
		std::vector<uint64_t> narrow;
		std::vector<int> basinOfBlock;
		std::vector<int> byWidth;
		std::vector<int> frontier;
		std::vector<int> frontierBasins;

		// Every basin found, with the room it has become part of
		std::vector<int> parents;
		std::vector<int> peaks;
		std::vector<std::vector<ColumnBlocks>> basinBlocks;

		// The widest way between two basins
		struct Opening
		{
			int from = 0;
			int to = 0;
			int width = 0;
		};

		std::vector<Opening> openings;
	};
}
