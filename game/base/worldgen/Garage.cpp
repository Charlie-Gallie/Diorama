#include "Garage.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "Patches.hpp"
#include "Structure.hpp"
#include "solar/text/Format.hpp"
#include "solar/world/World.hpp"

using namespace solar;

namespace
{
// Everything is in blocks, four to the meter, and the ground ends at 0.
constexpr Spot LOW = { -72, -1, -72 };
constexpr Spot HIGH = { 72, 40, 44 };

// The outside of the walls.
constexpr int WEST = -22;
constexpr int EAST = 23;
constexpr int NORTH = -46;
constexpr int SOUTH = -18;
constexpr int WALL_HEIGHT = 13;

// Between the workshop and the rooms beside it, and between those two.
constexpr int SIDE_WALL = 10;
constexpr int STORE_WALL = -32;

constexpr int DOOR_HEIGHT = 9;
constexpr int BAY_HEIGHT = 10;

// Where a car can drive in, from the first block to the last.
struct Range
{
	int first = 0;
	int last = 0;

	bool Holds(int in_value) const
	{
		return in_value >= first && in_value <= last;
	}
};

constexpr std::array<Range, 2> BAYS = { { { -19, -10 }, { -4, 5 } } };
constexpr Range OFFICE_DOOR = { 12, 15 };

// The office is reached through the store. A door straight from the workshop would cut off the wall between that door
// and the bay, which would then count as a pillar, and the workshop as somewhere outdoors.
constexpr Range OFFICE_TO_STORE = { 19, 22 };
constexpr Range STORE_TO_WORKSHOP = { -42, -39 };

// The shelter on the side.
constexpr int SHELTER_EAST = 35;
constexpr Range SHELTER_ALONG = { -44, -27 };

// Quarter turns, named after the side that the back of something is at. A roof rises towards it.
constexpr uint32_t TO_SOUTH = 0;
constexpr uint32_t TO_WEST = 1;
constexpr uint32_t TO_NORTH = 2;
constexpr uint32_t TO_EAST = 3;

// For what runs along z rather than along x.
constexpr uint32_t ALONG_Z = 1;

constexpr std::array<std::string_view, 3> PAINTS = { "green", "blue", "cream" };
constexpr std::array<std::string_view, 3> DRYNESS = { "dry", "pale", "plain" };

struct Types
{
	// The walls, for each paint. The side away from the sun is the worse one.
	std::array<world::BlockType, PAINTS.size()> boards = {};
	std::array<world::BlockType, PAINTS.size()> boardsOld = {};
	world::BlockType brick = world::airBlock;
	world::BlockType brickMoss = world::airBlock;
	world::BlockType post = world::airBlock;
	world::BlockType plaster = world::airBlock;
	std::array<world::BlockType, 3> windows = {};

	world::BlockType shingles = world::airBlock;
	world::BlockType shinglesMoss = world::airBlock;
	world::BlockType shinglesNew = world::airBlock;
	world::BlockType roofMetal = world::airBlock;
	world::BlockType roofBoards = world::airBlock;
	std::array<world::BlockType, 3> shelterRoof = {};
	world::BlockType shutter = world::airBlock;
	world::BlockType lift = world::airBlock;

	world::BlockType slab = world::airBlock;
	world::BlockType slabEdge = world::airBlock;
	world::BlockType slabCorner = world::airBlock;
	world::BlockType slabMoss = world::airBlock;
	world::BlockType slabMossEdge = world::airBlock;
	world::BlockType slabMossCorner = world::airBlock;
	world::BlockType officeFloor = world::airBlock;
	world::BlockType gravel = world::airBlock;
	world::BlockType dirt = world::airBlock;
	std::array<world::BlockType, DRYNESS.size()> grassWorn = {};
	std::array<world::BlockType, DRYNESS.size()> grassOld = {};
	std::array<world::BlockType, DRYNESS.size()> weeds = {};
	std::array<world::BlockType, DRYNESS.size()> weedsTall = {};
	std::array<world::BlockType, DRYNESS.size()> weedsSparse = {};

	world::BlockType benchTop = world::airBlock;
	world::BlockType benchLeg = world::airBlock;
	world::BlockType benchShelf = world::airBlock;
	world::BlockType benchDrawers = world::airBlock;
	world::BlockType cupboard = world::airBlock;
	world::BlockType shelfBooks = world::airBlock;
	world::BlockType shelfTins = world::airBlock;
	world::BlockType shelfBoxes = world::airBlock;
	world::BlockType shelfTools = world::airBlock;
	world::BlockType shelfEmpty = world::airBlock;
	world::BlockType pendant = world::airBlock;
	world::BlockType tube = world::airBlock;
	world::BlockType crate = world::airBlock;

	std::array<world::BlockType, 3> logs = {};
	std::array<world::BlockType, 3> fences = {};
	std::array<world::BlockType, 3> fencesBroken = {};
	world::BlockType fencePost = world::airBlock;
	world::BlockType rubble = world::airBlock;
	world::BlockType rubbleFew = world::airBlock;
	world::BlockType scrap = world::airBlock;
	world::BlockType scrapFew = world::airBlock;

	world::BlockType oak = world::airBlock;
	world::BlockType oakLeaf = world::airBlock;
	world::BlockType birch = world::airBlock;
	world::BlockType birchLeaf = world::airBlock;
	world::BlockType mapleLeaf = world::airBlock;
};

Types types;

// Made for the seed the first time a chunk is asked for, and then only copied from.
struct Built
{
	uint64_t seed = 0;
	Structure structure = Structure(LOW, HIGH);
};

std::optional<Built> built;

// Seeds of the separate choices, so that none of them go together.
enum Choice : uint64_t
{
	PAINT = 900,
	YARD_EDGE,
	YARD_FRAY,
	SLABS,
	WEEDS,
	PANES,
	ROOF,
	GOODS,
	FENCE,
	LEAVES,
};

// Puts up one garage.
class Builder
{
public:
	Builder(uint64_t in_seed, Structure& inout_structure) :
		seed(in_seed),
		structure(inout_structure)
	{
	}

	void Build()
	{
		LayYard();
		ClearInside();
		RaiseWalls();
		OpenDoors();
		SetWindows();
		RaiseRoof();
		FurnishWorkshop();
		FurnishOffice();
		FurnishStore();
		BuildShelter();
		ScatterOutside();
		PlantTree({ -43, 0, -34 }, 12, 9, types.oak, types.oakLeaf);
		PlantTree({ 47, 0, -52 }, 14, 9, types.birch, types.birchLeaf);
		PlantTree({ -60, 0, 6 }, 10, 7, types.oak, types.mapleLeaf);
		GrowWeeds();
	}

private:
	float Share(const Spot& in_spot, Choice in_choice) const
	{
		return ShareAt(in_spot.x, in_spot.y, in_spot.z, seed + in_choice);
	}

	float Patch(int in_x, int in_z, int in_size, Choice in_choice) const
	{
		return PatchAt(in_x, in_z, in_size, seed + in_choice);
	}

	void Put(const Spot& in_spot, world::BlockType in_type, uint32_t in_turn = 0)
	{
		structure.Put(in_spot, world::MakeBlock(in_type, in_turn));
	}

	void Fill(const Spot& in_low, const Spot& in_high, world::BlockType in_type, uint32_t in_turn = 0)
	{
		structure.Fill(in_low, in_high, world::MakeBlock(in_type, in_turn));
	}

	size_t GetPaint() const
	{
		return static_cast<size_t>(Hash(0, 0, 0, seed + PAINT) % PAINTS.size());
	}

	// One of a few, from where it is.
	template <size_t COUNT>
	world::BlockType PickFrom(
		const std::array<world::BlockType, COUNT>& in_types,
		const Spot& in_spot,
		Choice in_choice
	) const
	{
		return in_types[static_cast<size_t>(Hash(in_spot.x, in_spot.y, in_spot.z, seed + in_choice + 50) % COUNT)];
	}

	static bool IsInBuilding(int in_x, int in_z)
	{
		return in_x >= WEST && in_x <= EAST && in_z >= NORTH && in_z <= SOUTH;
	}

	// Concrete cast in slabs of a meter and a half, with the joints between them.
	void LaySlab(int in_x, int in_z, bool in_isMossy)
	{
		constexpr int SLAB = 6;

		const bool endsX = (in_x - LOW.x) % SLAB == SLAB - 1;
		const bool endsZ = (in_z - LOW.z) % SLAB == SLAB - 1;
		const Spot spot = { in_x, -1, in_z };

		if (endsX && endsZ)
		{
			Put(spot, in_isMossy ? types.slabMossCorner : types.slabCorner);
		}
		else if (endsX || endsZ)
		{
			Put(spot, in_isMossy ? types.slabMossEdge : types.slabEdge, endsX ? TO_EAST : TO_SOUTH);
		}
		else
		{
			Put(spot, in_isMossy ? types.slabMoss : types.slab);
		}
	}

	// Slabs around the building that break up further out, then gravel, and then grass that is worn less and less.
	void LayYard()
	{
		for (int z = LOW.z; z < HIGH.z; ++z)
		{
			for (int x = LOW.x; x < HIGH.x; ++x)
			{
				LayGround(x, z);
			}
		}
	}

	// How far out of the yard a place is, with about 1 where the slabs end.
	float GetWildness(int in_x, int in_z) const
	{
		const float alongX = (static_cast<float>(in_x) - 2.0f) / 37.0f;
		const float alongZ = (static_cast<float>(in_z) + 16.0f) / 33.0f;
		const float oval = alongX * alongX + alongZ * alongZ;

		// The way out to the south, where the cars have kept it bare.
		const float middle = -4.0f + 5.0f * std::sin(static_cast<float>(in_z) / 15.0f);
		const float fromDrive = std::abs(static_cast<float>(in_x) - middle) / 9.0f;
		const float drive = 0.55f + fromDrive * fromDrive * 0.5f + std::max(static_cast<float>(in_z), 0.0f) / 60.0f;

		const float edge = (Patch(in_x, in_z, 11, YARD_EDGE) - 0.5f) * 0.9f;
		const float fray = (Patch(in_x, in_z, 4, YARD_FRAY) - 0.5f) * 0.4f;

		return std::min(oval, drive) + edge + fray;
	}

	void LayGround(int in_x, int in_z)
	{
		constexpr int SLAB = 6;

		const Spot spot = { in_x, -1, in_z };
		const float fray = (Share(spot, YARD_FRAY) - 0.5f) * 0.16f;
		const float wildness = GetWildness(in_x, in_z) + fray;

		// A slab is there or not as a whole, but for its broken edges.
		const float slabShare = ShareAt((in_x - LOW.x) / SLAB, 0, (in_z - LOW.z) / SLAB, seed + SLABS);

		if (wildness + slabShare * 0.55f < 1.02f)
		{
			LaySlab(in_x, in_z, wildness + Patch(in_x, in_z, 13, WEEDS) * 0.9f > 0.95f);
		}
		else if (wildness < 1.0f)
		{
			Put(spot, types.gravel);
		}
		else if (wildness < 1.12f)
		{
			Put(spot, types.dirt);
		}
		else if (wildness < 1.45f)
		{
			const auto& grass = wildness < 1.25f ? types.grassOld : types.grassWorn;
			const float patch = Patch(in_x, in_z, 15, WEEDS);
			Put(spot, grass[patch < 0.35f ? 0 : patch < 0.6f ? 1
															 : 2]);
		}
	}

	void ClearInside()
	{
		Fill({ WEST, 0, NORTH }, { EAST, WALL_HEIGHT + 16, SOUTH }, world::airBlock);

		for (int z = NORTH; z <= SOUTH; ++z)
		{
			for (int x = WEST; x <= EAST; ++x)
			{
				LaySlab(x, z, false);
			}
		}

		Fill({ SIDE_WALL + 1, -1, STORE_WALL + 1 }, { EAST - 1, -1, SOUTH - 1 }, types.officeFloor);
	}

	// Under the slope of the roof, for a wall that goes all the way up. The first row above the walls is WALL_HEIGHT.
	static int GetRoofHeight(int in_z)
	{
		return WALL_HEIGHT - 1 + std::min(in_z - NORTH + 1, SOUTH + 1 - in_z);
	}

	void RaiseWalls()
	{
		constexpr int BRICK_HEIGHT = 4;

		const world::BlockType boards = types.boards[GetPaint()];
		const world::BlockType boardsOld = types.boardsOld[GetPaint()];

		Fill({ WEST, 0, SOUTH }, { EAST, BRICK_HEIGHT - 1, SOUTH }, types.brick);
		Fill({ WEST, BRICK_HEIGHT, SOUTH }, { EAST, WALL_HEIGHT - 1, SOUTH }, boards);
		Fill({ WEST, 0, NORTH }, { EAST, BRICK_HEIGHT - 1, NORTH }, types.brickMoss);
		Fill({ WEST, BRICK_HEIGHT, NORTH }, { EAST, WALL_HEIGHT - 1, NORTH }, boardsOld);

		for (int z = NORTH; z <= SOUTH; ++z)
		{
			const int top = GetRoofHeight(z) - 1;

			Fill({ WEST, 0, z }, { WEST, BRICK_HEIGHT - 1, z }, types.brickMoss);
			Fill({ WEST, BRICK_HEIGHT, z }, { WEST, top, z }, boardsOld);
			Fill({ EAST, 0, z }, { EAST, BRICK_HEIGHT - 1, z }, types.brick);
			Fill({ EAST, BRICK_HEIGHT, z }, { EAST, top, z }, boards);

			if (z > NORTH && z < SOUTH)
			{
				Fill({ SIDE_WALL, 0, z }, { SIDE_WALL, top, z }, types.plaster);
			}
		}

		Fill({ SIDE_WALL + 1, 0, STORE_WALL }, { EAST - 1, GetRoofHeight(STORE_WALL) - 1, STORE_WALL }, types.plaster);

		for (const int x : { WEST, EAST })
		{
			for (const int z : { NORTH, SOUTH })
			{
				Fill({ x, 0, z }, { x, WALL_HEIGHT - 1, z }, types.post);
			}
		}
	}

	void OpenDoors()
	{
		for (const Range& bay : BAYS)
		{
			Fill({ bay.first - 1, 0, SOUTH }, { bay.last + 1, BAY_HEIGHT, SOUTH }, types.post);
			Fill({ bay.first, 0, SOUTH }, { bay.last, BAY_HEIGHT - 1, SOUTH }, world::airBlock);
		}

		// One is rusted shut. With both open, the little wall between them would count as a pillar in a single opening,
		// and the workshop would be too open to be a room that can be seen into.
		Fill({ BAYS[0].first, 0, SOUTH }, { BAYS[0].last, BAY_HEIGHT - 1, SOUTH }, types.shutter, TO_NORTH);

		Fill({ OFFICE_DOOR.first - 1, 0, SOUTH }, { OFFICE_DOOR.last + 1, DOOR_HEIGHT, SOUTH }, types.post);
		Fill({ OFFICE_DOOR.first, 0, SOUTH }, { OFFICE_DOOR.last, DOOR_HEIGHT - 1, SOUTH }, world::airBlock);

		const Range& store = STORE_TO_WORKSHOP;
		Fill({ SIDE_WALL, 0, store.first - 1 }, { SIDE_WALL, DOOR_HEIGHT, store.last + 1 }, types.post);
		Fill({ SIDE_WALL, 0, store.first }, { SIDE_WALL, DOOR_HEIGHT - 1, store.last }, world::airBlock);

		const Range& office = OFFICE_TO_STORE;
		Fill({ office.first - 1, 0, STORE_WALL }, { office.last, DOOR_HEIGHT, STORE_WALL }, types.post);
		Fill({ office.first, 0, STORE_WALL }, { office.last, DOOR_HEIGHT - 1, STORE_WALL }, world::airBlock);
	}

	void SetWindow(const Spot& in_spot, uint32_t in_turn)
	{
		const float share = Share(in_spot, PANES);
		const size_t state = share < 0.62f ? 0 : share < 0.84f ? 1
															   : 2;
		Put(in_spot, types.windows[state], in_turn);
	}

	void SetWindowsAlongX(const Range& in_along, const Range& in_rows, int in_z)
	{
		for (int x = in_along.first; x <= in_along.last; ++x)
		{
			for (int y = in_rows.first; y <= in_rows.last; ++y)
			{
				SetWindow({ x, y, in_z }, 0);
			}
		}
	}

	void SetWindowsAlongZ(const Range& in_along, const Range& in_rows, int in_x)
	{
		for (int z = in_along.first; z <= in_along.last; ++z)
		{
			for (int y = in_rows.first; y <= in_rows.last; ++y)
			{
				SetWindow({ in_x, y, z }, ALONG_Z);
			}
		}
	}

	void SetWindows()
	{
		SetWindowsAlongX({ 18, 21 }, { 4, 7 }, SOUTH);
		SetWindowsAlongX({ -18, -13 }, { 6, 9 }, NORTH);
		SetWindowsAlongX({ -3, 2 }, { 6, 9 }, NORTH);
		SetWindowsAlongX({ 15, 18 }, { 6, 8 }, NORTH);
		SetWindowsAlongZ({ -41, -37 }, { 5, 8 }, WEST);
		SetWindowsAlongZ({ -28, -24 }, { 5, 8 }, WEST);

		// High up in the gables.
		SetWindowsAlongZ({ -33, -31 }, { 18, 20 }, WEST);
		SetWindowsAlongZ({ -33, -31 }, { 18, 20 }, EAST);
	}

	// Patched with whatever was at hand, and with a hole that nobody got round to.
	world::BlockType PickRoof(int in_x, int in_z, bool in_isNorth) const
	{
		const bool isHole = in_isNorth == false && std::abs(in_x + 15) + std::abs(in_z + 26) < 4 && in_x != -15;

		if (isHole)
		{
			return world::airBlock;
		}

		// Sheets of metal lie in rectangles, and single rows of shingles have been replaced.
		const int sheetX = (in_x - LOW.x) / 6;
		const int sheetZ = (in_z - LOW.z) / 5;
		const float sheet = ShareAt(sheetX, in_isNorth ? 1 : 0, sheetZ, seed + ROOF);

		if (sheet < 0.11f)
		{
			return types.roofMetal;
		}

		const float strip = ShareAt((in_x + in_z * 3 - LOW.x) / 5, 7, in_z, seed + ROOF);

		if (strip < 0.13f)
		{
			return types.shinglesNew;
		}

		return in_isNorth ? types.shinglesMoss : types.shingles;
	}

	void RaiseRoof()
	{
		constexpr int MIDDLE = (NORTH + SOUTH) / 2;

		for (int x = WEST - 1; x <= EAST + 1; ++x)
		{
			for (int z = NORTH - 1; z <= SOUTH + 1; ++z)
			{
				const int height = GetRoofHeight(z);

				if (z == MIDDLE)
				{
					Put({ x, height, z }, types.post, ALONG_Z);
					Put({ x, height - 1, z }, types.roofBoards);
					continue;
				}

				const bool isNorth = z < MIDDLE;
				const world::BlockType roof = PickRoof(x, z, isNorth);

				Put({ x, height, z }, roof, isNorth ? TO_SOUTH : TO_NORTH);

				if (roof != world::airBlock)
				{
					Put({ x, height - 1, z }, types.roofBoards);
				}
			}
		}

		// Beams that hold the walls together.
		for (const int x : { -18, -9, 0, 9 })
		{
			Fill({ x, WALL_HEIGHT - 1, NORTH + 1 }, { x, WALL_HEIGHT - 1, SOUTH - 1 }, types.post);
		}
	}

	// A bench with its back to the north wall, two blocks deep.
	void PlaceBench(const Range& in_along, int in_z)
	{
		constexpr int TOP = 2;

		for (int x = in_along.first; x <= in_along.last; ++x)
		{
			const int place = (x - in_along.first) % 6;

			for (int z = in_z; z <= in_z + 1; ++z)
			{
				Put({ x, TOP, z }, types.benchTop);

				if (place == 0)
				{
					Fill({ x, 0, z }, { x, TOP - 1, z }, types.benchLeg);
				}
				else if (place < 4)
				{
					Put({ x, 0, z }, types.benchShelf);
				}
			}

			if (place >= 4)
			{
				Fill({ x, 0, in_z + 1 }, { x, TOP - 1, in_z + 1 }, types.benchDrawers, TO_NORTH);
			}
		}
	}

	world::BlockType PickGoods(const Spot& in_spot) const
	{
		const std::array<world::BlockType, 5> goods = {
			types.shelfTins, types.shelfBoxes, types.shelfTools, types.shelfBoxes, types.shelfEmpty
		};

		return PickFrom(goods, in_spot, GOODS);
	}

	void FillShelves(const Spot& in_low, const Spot& in_high, uint32_t in_turn)
	{
		for (int z = in_low.z; z <= in_high.z; ++z)
		{
			for (int y = in_low.y; y <= in_high.y; ++y)
			{
				for (int x = in_low.x; x <= in_high.x; ++x)
				{
					Put({ x, y, z }, PickGoods({ x, y, z }), in_turn);
				}
			}
		}
	}

	void FurnishWorkshop()
	{
		PlaceBench({ -20, -8 }, NORTH + 1);
		Fill({ -20, 4, NORTH + 1 }, { -8, 4, NORTH + 1 }, types.shelfTools, TO_NORTH);
		FillShelves({ 4, 0, NORTH + 1 }, { 9, 4, NORTH + 1 }, TO_NORTH);
		Fill({ WEST + 1, 0, -35 }, { WEST + 1, 5, -32 }, types.cupboard, TO_WEST);

		// A lift with two posts around the second bay.
		for (const int x : { BAYS[1].first - 1, BAYS[1].last + 1 })
		{
			Fill({ x, 0, -33 }, { x, BAY_HEIGHT, -33 }, types.lift, ALONG_Z);
		}

		for (const int x : { -14, 1 })
		{
			Put({ x, WALL_HEIGHT - 2, -36 }, types.pendant);
			Put({ x, WALL_HEIGHT - 2, -25 }, types.pendant);
			Put({ x, WALL_HEIGHT - 1, -36 }, types.post);
			Put({ x, WALL_HEIGHT - 1, -25 }, types.post);
		}

		// What came down through the roof.
		for (const Spot& spot : { Spot{ -15, 0, -26 }, Spot{ -14, 0, -25 }, Spot{ -17, 0, -27 }, Spot{ -13, 0, -28 } })
		{
			Put(spot, spot.x % 2 == 0 ? types.scrapFew : types.scrap);
		}
	}

	void FurnishOffice()
	{
		// A desk under the window, with its drawers towards the room.
		Fill({ 18, 2, SOUTH - 2 }, { 21, 2, SOUTH - 1 }, types.benchTop);
		Fill({ 18, 0, SOUTH - 2 }, { 18, 1, SOUTH - 2 }, types.benchDrawers);
		Fill({ 21, 0, SOUTH - 2 }, { 21, 1, SOUTH - 2 }, types.benchDrawers);

		Fill({ EAST - 1, 0, -28 }, { EAST - 1, 5, -24 }, types.shelfBooks, TO_EAST);
		Fill({ EAST - 1, 3, -27 }, { EAST - 1, 4, -26 }, types.shelfBoxes, TO_EAST);
		Fill({ SIDE_WALL + 1, 0, -25 }, { SIDE_WALL + 1, 4, -23 }, types.cupboard, TO_WEST);
		Put({ 16, 0, -27 }, types.crate);

		Fill({ 16, WALL_HEIGHT - 1, STORE_WALL + 1 }, { 16, WALL_HEIGHT - 1, SOUTH - 1 }, types.post);
		Put({ 16, WALL_HEIGHT - 2, -25 }, types.pendant);
	}

	void FurnishStore()
	{
		FillShelves({ EAST - 1, 0, -45 }, { EAST - 1, 5, -37 }, TO_EAST);
		FillShelves({ 13, 0, STORE_WALL - 1 }, { 17, 5, STORE_WALL - 1 }, TO_SOUTH);

		for (const Spot& spot : { Spot{ 12, 0, -45 }, Spot{ 13, 0, -45 }, Spot{ 12, 1, -45 }, Spot{ 14, 0, -44 } })
		{
			Put(spot, types.crate);
		}

		Fill({ 16, WALL_HEIGHT - 1, NORTH + 1 }, { 16, WALL_HEIGHT - 1, STORE_WALL - 1 }, types.post);
		Put({ 16, WALL_HEIGHT - 2, -39 }, types.tube);
	}

	// A roof of metal sheets against the east wall, over firewood and what else has to stay dry.
	void BuildShelter()
	{
		constexpr int LOWEST = 7;

		for (int x = EAST + 1; x <= SHELTER_EAST; ++x)
		{
			const int step = SHELTER_EAST - x;

			for (int z = SHELTER_ALONG.first; z <= SHELTER_ALONG.last; ++z)
			{
				// A sheet has blown off.
				const bool isGone = x >= 30 && x <= 32 && z >= -33 && z <= -31;

				if (isGone == false)
				{
					Put({ x, LOWEST + step / 3, z }, types.shelterRoof[static_cast<size_t>(step % 3)], TO_WEST);
				}
			}
		}

		for (const int z : { SHELTER_ALONG.first, -36, SHELTER_ALONG.last })
		{
			Fill({ SHELTER_EAST, 0, z }, { SHELTER_EAST, LOWEST - 1, z }, types.post);
		}

		for (int x = EAST + 1; x <= EAST + 3; ++x)
		{
			for (int y = 0; y < 4 - (x - EAST - 1); ++y)
			{
				const world::BlockType log = PickFrom(types.logs, { x, y, 0 }, GOODS);
				Fill({ x, y, SHELTER_ALONG.first }, { x, y, SHELTER_ALONG.first + 8 }, log, ALONG_Z);
			}
		}

		for (const Spot& spot : { Spot{ 32, 0, -42 }, Spot{ 33, 0, -42 }, Spot{ 32, 1, -42 }, Spot{ 33, 0, -40 } })
		{
			Put(spot, types.crate);
		}
	}

	// Fences fall down a bit at a time, and were mended with other wood each time.
	void RunFence(const Range& in_along, int in_z)
	{
		for (int x = in_along.first; x <= in_along.last; ++x)
		{
			const Spot spot = { x, 0, in_z };
			const int board = (x - in_along.first) / 7;
			const auto wood = static_cast<size_t>(Hash(board, 0, in_z, seed + FENCE) % types.fences.size());

			if ((x - in_along.first) % 7 == 0)
			{
				Fill(spot, { x, 3, in_z }, types.fencePost);
				continue;
			}

			const float share = ShareAt(x / 2, 0, in_z, seed + FENCE);

			if (share > 0.82f)
			{
				continue;
			}

			const int height = share > 0.45f ? 2 : 3;
			Fill(spot, { x, height - 1, in_z }, types.fences[wood]);
			Put({ x, height, in_z }, types.fencesBroken[wood]);
		}
	}

	void ScatterOutside()
	{
		RunFence({ -68, -25 }, -50);
		RunFence({ 37, 66 }, -46);

		// Bricks and boards left by the west wall and behind the shelter.
		for (int x = -34; x <= -24; ++x)
		{
			for (int z = -46; z <= -37; ++z)
			{
				const Spot spot = { x, 0, z };
				const float fromMiddle = std::hypot(static_cast<float>(x) + 28.0f, static_cast<float>(z) + 42.0f);
				const float share = Share(spot, GOODS);

				if (fromMiddle + share * 3.0f < 4.0f)
				{
					Put(spot, share < 0.5f ? types.rubble : types.scrap);
				}
				else if (fromMiddle + share * 9.0f < 7.5f)
				{
					Put(spot, share < 0.25f ? types.rubbleFew : types.scrapFew);
				}
			}
		}
	}

	void PlantTree(const Spot& in_spot, int in_height, int in_reach, world::BlockType in_wood, world::BlockType in_leaf)
	{
		constexpr int BALLS = 7;

		for (int ball = 0; ball < BALLS; ++ball)
		{
			const bool isMiddle = ball == 0;
			const float angle = static_cast<float>(ball) * 1.05f + Share({ ball, 1, in_spot.x }, LEAVES);
			const float away = isMiddle ? 0.0f : static_cast<float>(in_reach) * 0.55f;
			const float up = isMiddle ? 2.0f : (Share({ ball, 2, in_spot.x }, LEAVES) - 0.45f) * 6.0f;
			const float reach = static_cast<float>(in_reach) * (isMiddle ? 0.75f : 0.56f);

			const Spot middle = {
				in_spot.x + static_cast<int>(std::lround(std::cos(angle) * away)),
				in_spot.y + in_height + 2 + static_cast<int>(std::lround(up)),
				in_spot.z + static_cast<int>(std::lround(std::sin(angle) * away)),
			};

			GrowLeaves(middle, reach, in_leaf);
		}

		// Wider at the foot.
		Fill(in_spot, { in_spot.x + 1, in_height + 2, in_spot.z + 1 }, in_wood);

		for (const Spot& root : { Spot{ -1, 0, 0 }, Spot{ 2, 0, 1 }, Spot{ 0, 0, 2 }, Spot{ 1, 0, -1 } })
		{
			Put({ in_spot.x + root.x, 0, in_spot.z + root.z }, in_wood);
		}
	}

	void GrowLeaves(const Spot& in_middle, float in_reach, world::BlockType in_leaf)
	{
		const int reach = static_cast<int>(std::ceil(in_reach));

		for (int z = -reach; z <= reach; ++z)
		{
			for (int y = -reach; y <= reach; ++y)
			{
				for (int x = -reach; x <= reach; ++x)
				{
					const Spot spot = { in_middle.x + x, in_middle.y + y, in_middle.z + z };
					const float away = std::hypot(
						static_cast<float>(x), static_cast<float>(y) * 1.3f, static_cast<float>(z)
					);

					if (away + Share(spot, LEAVES) * 1.4f < in_reach)
					{
						Put(spot, in_leaf);
					}
				}
			}
		}
	}

	// In the joints and along the walls, and taller where nobody walks.
	void GrowWeeds()
	{
		for (int z = LOW.z; z < HIGH.z; ++z)
		{
			for (int x = LOW.x; x < HIGH.x; ++x)
			{
				if (IsInBuilding(x, z) == false)
				{
					GrowWeedsAt(x, z);
				}
			}
		}
	}

	void GrowWeedsAt(int in_x, int in_z)
	{
		const Spot spot = { in_x, 0, in_z };
		const float wildness = GetWildness(in_x, in_z);

		if (wildness > 2.0f || structure.IsTouched(spot))
		{
			return;
		}

		const bool isAtWall = in_x >= WEST - 1 && in_x <= EAST + 1 && in_z >= NORTH - 1 && in_z <= SOUTH + 1;
		const bool isInLine = BAYS[0].Holds(in_x) || BAYS[1].Holds(in_x) || OFFICE_DOOR.Holds(in_x);
		const bool isAtBay = in_z == SOUTH + 1 && isInLine;
		const float patch = Patch(in_x, in_z, 6, WEEDS);
		const float share = Share(spot, WEEDS);

		// How much of a place they take. They are thickest along the walls, and nothing grows where a door opens.
		float cover = std::max(patch - 0.5f, 0.0f) * (wildness < 0.8f ? 0.25f : 0.9f);

		if (isAtWall)
		{
			cover = isAtBay ? 0.0f : 0.5f;
		}

		if (share >= cover)
		{
			return;
		}

		const bool isTall = patch > 0.66f && (isAtWall || wildness > 0.9f);
		const auto& low = wildness < 0.8f ? types.weedsSparse : types.weeds;
		const auto& kinds = isTall ? types.weedsTall : low;

		Put(spot, PickFrom(kinds, spot, WEEDS));
	}

	uint64_t seed = 0;
	Structure& structure;
};
}

void garage::Initialize()
{
	const auto find = [](std::string_view in_name)
	{
		return world::FindBlockType(in_name);
	};

	for (size_t index = 0; index < PAINTS.size(); ++index)
	{
		types.boards[index] =
			find(text::Format("base:wood[type=driftwood,style=upright,paint={},wear=worn]", PAINTS[index]));
		types.boardsOld[index] =
			find(text::Format("base:wood[type=driftwood,style=upright,paint={},wear=old]", PAINTS[index]));
	}

	for (size_t index = 0; index < DRYNESS.size(); ++index)
	{
		const std::string_view moisture = DRYNESS[index];
		types.grassWorn[index] = find(text::Format("base:grass[moisture={},wear=worn]", moisture));
		types.grassOld[index] = find(text::Format("base:grass[moisture={},wear=old]", moisture));
		types.weeds[index] = find(text::Format("base:weeds[moisture={}]", moisture));
		types.weedsTall[index] = find(text::Format("base:weeds[moisture={},growth=tall]", moisture));
		types.weedsSparse[index] = find(text::Format("base:weeds[moisture={},growth=sparse]", moisture));
	}

	types.brick = find("base:stone[type=clay,cut=small_bricks,wear=worn]");
	types.brickMoss = find("base:stone[type=clay,cut=small_bricks,wear=old,moss=some]");
	types.post = find("base:wood[type=walnut,style=beam,wear=worn]");
	types.plaster = find("base:plaster[wear=worn]");
	types.windows = {
		find("base:window[panes=dusty,paint=white,wear=worn]"),
		find("base:window[panes=whole,paint=white,wear=worn]"),
		find("base:window[panes=broken,paint=white,wear=worn]"),
	};

	types.shingles = find("base:wood[type=driftwood,style=shingles,wear=worn]");
	types.shinglesMoss = find("base:wood[type=driftwood,style=shingles,wear=old,moss=some]");
	types.shinglesNew = find("base:wood[type=oak,style=shingles]");
	types.roofMetal = find("base:metal[type=zinc,style=roof,wear=old]");
	types.roofBoards = find("base:wood[type=pine]");
	types.shelterRoof = {
		find("base:metal[type=zinc,style=roof_low,wear=worn]"),
		find("base:metal[type=zinc,style=roof_middle,wear=worn]"),
		find("base:metal[type=zinc,style=roof_high,wear=worn]"),
	};
	types.shutter = find("base:metal[type=zinc,style=roller,wear=old]");
	types.lift = find("base:metal[style=beam,paint=yellow,wear=worn]");

	types.slab = find("base:stone[type=concrete,cut=smooth,wear=worn]");
	types.slabEdge = find("base:stone[type=concrete,cut=edge,wear=worn]");
	types.slabCorner = find("base:stone[type=concrete,cut=corner,wear=worn]");
	types.slabMoss = find("base:stone[type=concrete,cut=smooth,wear=worn,moss=some]");
	types.slabMossEdge = find("base:stone[type=concrete,cut=edge,wear=worn,moss=some]");
	types.slabMossCorner = find("base:stone[type=concrete,cut=corner,wear=worn,moss=some]");
	types.officeFloor = find("base:wood[type=oak,style=parquet,wear=worn]");
	types.gravel = find("base:gravel");
	types.dirt = find("base:dirt");

	types.benchTop = find("base:bench[wear=worn]");
	types.benchLeg = find("base:bench[style=leg]");
	types.benchShelf = find("base:bench[style=shelf]");
	types.benchDrawers = find("base:bench[type=walnut,style=drawers]");
	types.cupboard = find("base:bench[type=pine,style=cupboard,paint=green]");
	types.shelfBooks = find("base:shelf");
	types.shelfTins = find("base:shelf[goods=tins]");
	types.shelfBoxes = find("base:shelf[goods=boxes]");
	types.shelfTools = find("base:shelf[goods=tools]");
	types.shelfEmpty = find("base:shelf[goods=empty]");
	types.pendant = find("base:lamp");
	types.tube = find("base:lamp[type=steel,style=tube]");
	types.crate = find("base:crate");

	types.logs = {
		find("base:wood[type=oak,style=log]"),
		find("base:wood[type=birch,style=log]"),
		find("base:wood[type=pine,style=log]"),
	};
	types.fences = {
		find("base:fence[type=driftwood]"), find("base:fence[wear=worn]"), find("base:fence[paint=white,wear=old]")
	};
	types.fencesBroken = {
		find("base:fence[type=driftwood,style=broken]"),
		find("base:fence[style=broken,wear=worn]"),
		find("base:fence[style=broken,paint=white,wear=old]"),
	};
	types.fencePost = find("base:fence[type=driftwood,style=post]");
	types.rubble = find("base:rubble");
	types.rubbleFew = find("base:rubble[amount=few]");
	types.scrap = find("base:scrap[type=driftwood]");
	types.scrapFew = find("base:scrap[type=driftwood,amount=few]");

	types.oak = find("base:wood[type=oak,style=trunk]");
	types.oakLeaf = find("base:leaf");
	types.birch = find("base:wood[type=birch,style=trunk]");
	types.birchLeaf = find("base:leaf[type=leaf_birch]");
	types.mapleLeaf = find("base:leaf[type=leaf_maple]");

	built.reset();
}

void garage::Place(const world::ChunkCoord& in_chunk, uint64_t in_seed, std::span<world::BlockEntry> inout_blocks)
{
	if (built.has_value() == false || built->seed != in_seed)
	{
		built.emplace();
		built->seed = in_seed;
		Builder(in_seed, built->structure).Build();
	}

	built->structure.CopyTo(in_chunk, inout_blocks);
}
