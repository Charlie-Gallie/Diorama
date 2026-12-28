#include "Village.hpp"

#include "Hash.hpp"
#include "solar/world/World.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>

using namespace solar;

namespace
{
	// Measured in blocks throughout, four to the metre
	constexpr int storeyHeight = 12;
	constexpr int doorWidth = 6;
	constexpr int doorHeight = 9;

	// How far the roof reaches past the walls, and how far an upper storey can lean out over the street
	constexpr int eaves = 2;
	constexpr int jettyDepth = 2;

	// The stairs, one block up for each block along
	constexpr int stairWidth = 4;
	constexpr int stairRun = storeyHeight - 1;

	// How far outside its walls a building may put anything, which is what bounds the search for it
	constexpr int reachFront = 6;
	constexpr int reachSide = 4;

	struct Roof
	{
		world::BlockType slope = world::airBlock;
		world::BlockType corner = world::airBlock;
	};

	struct Palette
	{
		world::BlockType stone = world::airBlock;
		world::BlockType brick = world::airBlock;
		world::BlockType timber = world::airBlock;
		world::BlockType planks = world::airBlock;
		world::BlockType path = world::airBlock;
		world::BlockType gravel = world::airBlock;
		world::BlockType window = world::airBlock;
		world::BlockType flowers = world::airBlock;
		world::BlockType leaf = world::airBlock;
		world::BlockType crate = world::airBlock;
		world::BlockType lantern = world::airBlock;
		world::BlockType shelf = world::airBlock;
		world::BlockType fence = world::airBlock;
		world::BlockType rug = world::airBlock;
		world::BlockType awningCream = world::airBlock;

		// Chosen between for each building
		std::array<world::BlockType, 3> plasters = {};
		std::array<world::BlockType, 3> awnings = {};
		std::array<world::BlockType, 3> shutters = {};
		std::array<Roof, 3> roofs = {};
	};

	Palette types;

	enum class Kind
	{
		HOUSE,
		SHOP,
	};

	// Which way a building's front looks
	enum class Facing
	{
		SOUTH, // +z
		WEST, // -x
	};

	enum class RoofShape
	{
		GABLE_SIDES, // The ridge runs along the front, so the triangles are at the sides
		GABLE_FRONT, // The ridge runs front to back, so a triangle faces the street
		HIPPED, // Slopes on all four sides
	};

	// Where a building may stand: the middle of its front, in blocks. The fronts are far enough apart for
	// the widest building
	struct Lot
	{
		int64_t x = 0;
		int64_t z = 0;
		Facing facing = Facing::SOUTH;
		Kind kind = Kind::HOUSE;
	};

	constexpr std::array<Lot, 4> lots = { {
		{ .x = -54, .z = -36, .facing = Facing::SOUTH, .kind = Kind::HOUSE },
		{ .x = -4, .z = -36, .facing = Facing::SOUTH, .kind = Kind::SHOP },
		{ .x = 46, .z = -36, .facing = Facing::SOUTH, .kind = Kind::HOUSE },
		{ .x = 58, .z = 22, .facing = Facing::WEST, .kind = Kind::SHOP },
	} };

	// Everything decided about one building. Its own space is u along the front, v back from the front wall
	// and y up from the ground, all starting at 0
	struct Plan
	{
		Lot lot;
		uint64_t seed = 0;

		int width = 0;
		int depth = 0;
		int storeys = 1;

		// How far the front of the upper storey stands out past the wall below
		int jetty = 0;

		RoofShape roofShape = RoofShape::GABLE_SIDES;
		Roof roof;

		// Plaster shows its timber frame, brick stands on its own
		world::BlockType wall = world::airBlock;
		bool framed = true;

		world::BlockType shutter = world::airBlock;
		world::BlockType awning = world::airBlock;

		// Where the door starts along the front
		int door = 0;
		bool porch = false;

		// The middle of the chimney along the left wall
		int chimney = 0;

		int WallTop() const { return storeys * storeyHeight; }

		// The highest the roof gets above its eaves
		int RoofRise() const
		{
			const int acrossU = (width + 2 * eaves) / 2 - 1;
			const int acrossV = (depth + jetty + 2 * eaves) / 2 - 1;

			switch (roofShape)
			{
			case RoofShape::GABLE_SIDES: return acrossV;
			case RoofShape::GABLE_FRONT: return acrossU;
			case RoofShape::HIPPED: break;
			}

			return std::min(acrossU, acrossV);
		}

		// Clears the ridge where the ridge meets the chimney's wall, and only the slope beside it otherwise
		int ChimneyTop() const { return WallTop() - eaves + (roofShape == RoofShape::GABLE_SIDES ? RoofRise() : 8) + 4; }

		// The highest block of any of it, which on a tall roof is the ridge rather than the chimney
		int Top() const { return std::max(ChimneyTop(), WallTop() - eaves + RoofRise()); }
	};

	// The nth choice a building makes, from 0 up to but not including in_count
	int Choose(const Plan& in_plan, int in_choice, int in_count)
	{
		return static_cast<int>(Hash(in_choice, 0, 0, in_plan.seed) % static_cast<uint64_t>(in_count));
	}

	Plan MakePlan(int in_lot, uint64_t in_seed)
	{
		Plan plan;
		plan.lot = lots[static_cast<size_t>(in_lot)];
		plan.seed = Hash(in_lot, 0, 0, in_seed + 40);

		const bool isShop = plan.lot.kind == Kind::SHOP;

		// Always even, so both slopes of a roof meet at a peak
		plan.width = (isShop ? 32 : 30) + 2 * Choose(plan, 1, 5);
		plan.depth = 26 + 2 * Choose(plan, 2, 4);
		plan.storeys = Choose(plan, 3, 3) == 0 ? 1 : 2;
		plan.jetty = plan.storeys > 1 && Choose(plan, 4, 2) == 0 ? jettyDepth : 0;

		// Dealt out in turn from a start the seed picks, so neighbours never match
		const int deal = static_cast<int>(Hash(0, 1, 0, in_seed + 41) % 3u);
		plan.roof = types.roofs[static_cast<size_t>((in_lot + deal) % 3)];
		plan.shutter = types.shutters[static_cast<size_t>((in_lot + deal + 1) % 3)];
		plan.awning = types.awnings[static_cast<size_t>((in_lot / 2 + deal) % 3)];

		const int wall = (in_lot + static_cast<int>(Hash(0, 2, 0, in_seed + 41) % 4u)) % 4;
		plan.framed = wall < 3;
		plan.wall = plan.framed ? types.plasters[static_cast<size_t>(wall)] : types.brick;

		// A wide building with its ridge running back would have a roof taller than its walls
		const int shape = Choose(plan, 5, 3);
		plan.roofShape = shape == 0 ? RoofShape::HIPPED : (shape == 1 && plan.width <= 34 ? RoofShape::GABLE_FRONT : RoofShape::GABLE_SIDES);

		const int middle = (plan.width - doorWidth) / 2;
		plan.door = isShop && Choose(plan, 6, 2) == 0 ? 4 : middle - 4 + 4 * Choose(plan, 7, 3);
		plan.porch = isShop == false && plan.jetty == 0;
		plan.chimney = plan.depth / 2 - 3 + 2 * Choose(plan, 8, 3);

		return plan;
	}

	// The quarter turn that points a block's unturned +z along a direction in the building's own space
	uint32_t TurnTowards(const Plan& in_plan, int in_u, int in_v)
	{
		const int x = in_plan.lot.facing == Facing::SOUTH ? in_u : in_v;
		const int z = in_plan.lot.facing == Facing::SOUTH ? -in_v : in_u;

		if (z != 0)
		{
			return z > 0 ? 0 : 2;
		}

		return x < 0 ? 1 : 3;
	}

	// The turn that points a roof corner, which unturned rises towards +x and +z, along both directions
	uint32_t TurnCorner(const Plan& in_plan, int in_u, int in_v)
	{
		const int x = in_plan.lot.facing == Facing::SOUTH ? in_u : in_v;
		const int z = in_plan.lot.facing == Facing::SOUTH ? -in_v : in_u;

		if (x > 0)
		{
			return z > 0 ? 0 : 3;
		}

		return z > 0 ? 1 : 2;
	}

	// What a building puts at one place, which may be air. Nothing at all means whatever is there stays
	using Placed = std::optional<world::BlockEntry>;

	constexpr world::BlockEntry air = world::MakeBlock(world::airBlock);

	bool Within(int in_value, int in_from, int in_count)
	{
		return in_value >= in_from && in_value < in_from + in_count;
	}

	// The brick stack against the left wall, with a hearth open to the room behind it
	Placed Chimney(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		const int across = in_v - in_plan.chimney;

		if (in_y < 0 || in_y >= in_plan.ChimneyTop() || std::abs(across) > 2 || in_u < -2 || in_u > 0)
		{
			return std::nullopt;
		}

		// The hearth
		if (in_u >= -1 && in_y < 4 && std::abs(across) <= 1)
		{
			return in_u == -1 && in_y == 0 && across == 0 ? world::MakeBlock(types.lantern) : air;
		}

		// Two flues open at the top
		if (in_u == -1 && std::abs(across) == 1 && in_y >= in_plan.ChimneyTop() - 1)
		{
			return air;
		}

		return world::MakeBlock(in_y == in_plan.ChimneyTop() - 2 ? types.stone : types.brick);
	}

	// How far in from the edge of the roof a place is, which is also how high the roof stands there
	int RoofHeight(const Plan& in_plan, int in_u, int in_v, uint32_t& out_turn, bool& out_isCorner)
	{
		const int left = in_u + eaves;
		const int right = in_plan.width + eaves - 1 - in_u;
		const int front = in_v + in_plan.jetty + eaves;
		const int back = in_plan.depth + eaves - 1 - in_v;

		const int acrossU = std::min(left, right);
		const int acrossV = std::min(front, back);
		const int towardsU = left <= right ? 1 : -1;
		const int towardsV = front <= back ? 1 : -1;

		out_isCorner = false;

		if (acrossU < 0 || acrossV < 0)
		{
			return -1;
		}

		const bool slopesAlongU = in_plan.roofShape == RoofShape::GABLE_FRONT || (in_plan.roofShape == RoofShape::HIPPED && acrossU < acrossV);

		if (in_plan.roofShape == RoofShape::HIPPED && acrossU == acrossV)
		{
			out_isCorner = true;
			out_turn = TurnCorner(in_plan, towardsU, towardsV);
			return acrossU;
		}

		out_turn = slopesAlongU ? TurnTowards(in_plan, towardsU, 0) : TurnTowards(in_plan, 0, towardsV);

		return slopesAlongU ? acrossU : acrossV;
	}

	Placed RoofAt(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		uint32_t turn = 0;
		bool isCorner = false;
		const int height = RoofHeight(in_plan, in_u, in_v, turn, isCorner);

		if (height < 0)
		{
			return std::nullopt;
		}

		const int surface = in_plan.WallTop() - eaves + height;

		if (in_y == surface)
		{
			return world::MakeBlock(isCorner ? in_plan.roof.corner : in_plan.roof.slope, turn);
		}

		// Boarded underneath, which closes the gaps between one row of slopes and the next. The gable
		// ends show it as a dark edge
		if (in_y == surface - 1)
		{
			const bool isVerge = in_u < 0 || in_u >= in_plan.width || in_v < -in_plan.jetty || in_v >= in_plan.depth;

			return world::MakeBlock(isVerge ? types.timber : types.planks, TurnTowards(in_plan, 1, 0));
		}

		if (in_y > surface)
		{
			return std::nullopt;
		}

		// The triangle a gable leaves between the top of the wall and the roof
		if (in_y >= in_plan.WallTop())
		{
			const bool atSides = in_plan.roofShape == RoofShape::GABLE_SIDES && (in_u == 0 || in_u == in_plan.width - 1) && Within(in_v, -in_plan.jetty, in_plan.depth + in_plan.jetty);
			const bool atEnds = in_plan.roofShape == RoofShape::GABLE_FRONT && (in_v == -in_plan.jetty || in_v == in_plan.depth - 1) && Within(in_u, 0, in_plan.width);

			if (atSides || atEnds)
			{
				// Counted from the middle outwards, the same both ways
				const int start = atSides ? -in_plan.jetty : 0;
				const int length = atSides ? in_plan.depth + in_plan.jetty : in_plan.width;
				const int fromMiddle = std::abs(2 * (atSides ? in_v : in_u) - 2 * start - length + 1) / 2;
				const int row = in_y - in_plan.WallTop();

				// A small window high up, in a timber frame
				if (fromMiddle < 2 && Within(row, 3, 3))
				{
					return world::MakeBlock(types.window, atSides ? TurnTowards(in_plan, 1, 0) : TurnTowards(in_plan, 0, 1));
				}

				const bool isFrame = (fromMiddle <= 2 && Within(row, 2, 5)) || (in_plan.framed && (row == 0 || fromMiddle % 6 == 2));

				return world::MakeBlock(isFrame ? types.timber : in_plan.wall);
			}
		}

		return std::nullopt;
	}

	// The part of a wall between two uprights, which holds a window or is filled in
	struct Bay
	{
		int index = 0;
		int position = 0;
		int size = 0;
	};

	// Divides the wall between its corners into bays about 2 m wide
	Bay BayAt(int in_along, int in_length)
	{
		const int inner = in_length - 2;
		const int count = std::max(inner / 8, 1);
		const int along = in_along - 1;
		const int index = along * count / inner;
		const int start = (index * inner + count - 1) / count;
		const int end = ((index + 1) * inner + count - 1) / count;

		return { .index = index, .position = along - start, .size = end - start };
	}

	struct Wall
	{
		// The direction into the building
		int inwardU = 0;
		int inwardV = 0;

		// Which wall it is, for the choices made about it: front, back, left, right
		int side = 0;
		int along = 0;
		int length = 0;
	};

	// Whether the bay's window has shutters and flowers under it, or there is no window at all
	bool HasWindow(const Plan& in_plan, const Wall& in_wall, const Bay& in_bay, int in_storey)
	{
		const bool isFront = in_wall.side == 0;
		const bool isGround = in_storey == 0;
		const int bayStart = in_wall.along - in_bay.position;

		// The back of the ground floor is where the shelves stand
		if (in_wall.side == 1 && isGround)
		{
			return false;
		}

		// Behind the chimney
		if (in_wall.side == 2 && bayStart <= in_plan.chimney + 3 && bayStart + in_bay.size > in_plan.chimney - 3)
		{
			return false;
		}

		// Where the door is
		if (isFront && isGround && bayStart <= in_plan.door + doorWidth && bayStart + in_bay.size >= in_plan.door)
		{
			return false;
		}

		return isFront || Hash(in_wall.side, in_storey, in_bay.index, in_plan.seed) % 3u != 0;
	}

	world::BlockEntry WallAt(const Plan& in_plan, const Wall& in_wall, int in_y)
	{
		const int storey = in_y / storeyHeight;
		const int row = in_y % storeyHeight;
		const bool isFront = in_wall.side == 0;
		const bool isGround = storey == 0;
		const bool isShopFront = in_plan.lot.kind == Kind::SHOP && isFront && isGround;

		const world::BlockEntry timber = world::MakeBlock(types.timber);
		const world::BlockEntry stone = world::MakeBlock(types.stone);
		const world::BlockEntry pane = world::MakeBlock(types.window, TurnTowards(in_plan, in_wall.inwardU, in_wall.inwardV));
		const world::BlockEntry trim = in_plan.framed ? timber : stone;

		if (isFront && isGround && in_y <= doorHeight && Within(in_wall.along, in_plan.door - 1, doorWidth + 2))
		{
			const bool isOpening = in_y < doorHeight && Within(in_wall.along, in_plan.door, doorWidth);

			return isOpening ? air : timber;
		}

		if (in_wall.along == 0 || in_wall.along == in_wall.length - 1 || row == storeyHeight - 1)
		{
			return trim;
		}

		// A shop shows what it sells: glass nearly from the ground up, between thin uprights
		if (isShopFront)
		{
			if (row < 2)
			{
				return stone;
			}

			return row > 8 || in_wall.along % 6 == 5 ? timber : pane;
		}

		if (isGround && row < 2)
		{
			return stone;
		}

		const Bay bay = BayAt(in_wall.along, in_wall.length);
		const bool hasWindow = HasWindow(in_plan, in_wall, bay, storey);

		if (hasWindow)
		{
			const int windowStart = (bay.size - 4 + 1) / 2;

			if (Within(bay.position, windowStart, 4) && Within(row, 4, 5))
			{
				return pane;
			}

			if (Within(bay.position, windowStart - 1, 6) && (row == 3 || row == 9))
			{
				return trim;
			}
		}

		if (in_plan.framed)
		{
			if (bay.position == 0 && bay.index > 0)
			{
				return timber;
			}

			// Upstairs, a brace across each bay with no window, leaning one way then the other
			const int brace = (row * bay.size) / storeyHeight;

			if (hasWindow == false && isGround == false && bay.position == (bay.index % 2 == 0 ? brace : bay.size - 1 - brace))
			{
				return timber;
			}
		}

		return world::MakeBlock(in_plan.wall);
	}

	// The stairs run up along the right wall towards the back
	int StairStart(const Plan& in_plan)
	{
		return in_plan.depth - 6 - stairRun;
	}

	// Floors, stairs and furniture
	world::BlockEntry InsideAt(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		const int storey = in_y / storeyHeight;
		const int row = in_y % storeyHeight;
		const bool isShop = in_plan.lot.kind == Kind::SHOP;
		const int step = in_v - StairStart(in_plan);
		const int stairs = in_plan.width - 1 - stairWidth;
		const bool overStairs = in_plan.storeys > 1 && in_u >= stairs && Within(step, 0, stairRun);

		const world::BlockEntry planks = world::MakeBlock(types.planks, TurnTowards(in_plan, 1, 0));
		const world::BlockEntry timber = world::MakeBlock(types.timber);

		if (overStairs && storey == 0)
		{
			return in_y == step || in_y == step - 1 ? planks : air;
		}

		if (row == storeyHeight - 1)
		{
			if (storey + 1 < in_plan.storeys)
			{
				return planks;
			}

			// The top storey is open to the roof, with beams tying the walls together
			return in_v > 0 && in_v % 8 == 4 ? timber : air;
		}

		// Shelves the length of the back wall, as far as the stairs
		if (storey == 0 && in_v == in_plan.depth - 2 && in_u < stairs - 2 && in_u > 1 && Within(row, 1, isShop ? 7 : 4))
		{
			return world::MakeBlock(types.shelf, TurnTowards(in_plan, 0, 1));
		}

		if (storey > 0)
		{
			// A rail round the open side of the stairs
			if (row < 3 && ((in_u == stairs - 1 && Within(step, -1, stairRun + 1)) || (in_u >= stairs && step == -1)))
			{
				return world::MakeBlock(types.fence, in_u >= stairs ? TurnTowards(in_plan, 0, 1) : TurnTowards(in_plan, 1, 0));
			}
		}

		// The bed is upstairs where there is one
		if (storey == in_plan.storeys - 1 && isShop == false)
		{
			const int bedU = in_u - (stairs - 9);
			const int bedV = in_v - (in_plan.depth - (storey == 0 ? 13 : 10));

			if (Within(bedU, 0, 5) && Within(bedV, 0, 8))
			{
				if (row == 0)
				{
					return planks;
				}

				if (row == 1)
				{
					return world::MakeBlock(bedV >= 6 ? types.plasters[0] : types.rug);
				}

				return row == 2 && bedV == 7 ? timber : air;
			}
		}

		if (storey > 0)
		{
			return air;
		}

		if (isShop)
		{
			// The counter, with room to walk round the end of it nearest the stairs
			if (in_v == in_plan.depth - 10 && Within(in_u, 2, stairs - 6))
			{
				if (row < 4)
				{
					return row == 3 ? timber : planks;
				}

				return row == 4 && in_u % 7 == 4 ? world::MakeBlock(types.lantern) : air;
			}

			// Goods on the floor by the window
			if (Within(in_v, 2, 2) && Within(in_u, stairs - 5, 4) && row < 1 + static_cast<int>(Hash(in_u, 3, in_v, in_plan.seed) % 3u))
			{
				return world::MakeBlock(types.crate);
			}

			return air;
		}

		// A table before the fire with a stool at each end
		const int tableU = in_u - 5;
		const int tableV = in_v - (in_plan.chimney - 3);

		if (Within(tableU, 0, 4) && Within(tableV, 0, 7))
		{
			const bool isLeg = (tableU == 0 || tableU == 3) && (tableV == 0 || tableV == 6);

			if (row == 2)
			{
				return planks;
			}

			return row < 2 && isLeg ? timber : air;
		}

		if (Within(tableU, 1, 2) && (Within(tableV, -3, 2) || Within(tableV, 8, 2)) && row == 0)
		{
			return timber;
		}

		return air;
	}

	// A small gabled roof on two posts over a front door
	Placed Porch(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		constexpr int overhang = 2;
		constexpr int reach = 4;

		const int left = in_u - (in_plan.door - overhang);
		const int right = in_plan.door + doorWidth + overhang - 1 - in_u;

		if (in_v >= 0 || in_v < -reach || left < 0 || right < 0)
		{
			return std::nullopt;
		}

		const int height = std::min(left, right);
		const int surface = doorHeight + height;

		if (in_y == surface)
		{
			return world::MakeBlock(in_plan.roof.slope, TurnTowards(in_plan, left <= right ? 1 : -1, 0));
		}

		if (in_v != -reach + 1)
		{
			return std::nullopt;
		}

		if (height == 1 && in_y >= 0 && in_y < surface)
		{
			return world::MakeBlock(types.timber);
		}

		if (height > 1 && in_y >= doorHeight && in_y < surface)
		{
			return world::MakeBlock(in_y == doorHeight ? types.timber : in_plan.wall);
		}

		return std::nullopt;
	}

	// What stands against the front and out to the street
	Placed FrontAt(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		const bool isShop = in_plan.lot.kind == Kind::SHOP;
		const bool atDoor = Within(in_u, in_plan.door - 1, doorWidth + 2);

		if (in_y < 0)
		{
			// Cobbles from the door to the street
			return in_y == -1 && Within(in_u, in_plan.door, doorWidth) ? Placed(world::MakeBlock(types.path)) : std::nullopt;
		}

		// The underside of an upper storey that leans out, on brackets
		if (in_plan.jetty > 0 && in_v >= -in_plan.jetty && in_y == storeyHeight - 1 && Within(in_u, 0, in_plan.width))
		{
			return world::MakeBlock(types.timber);
		}

		// A lamp either side of the door, hanging from under the awning or against the wall
		if (in_v == -1 && in_y == 7 && (in_u == in_plan.door - 2 || in_u == in_plan.door + doorWidth + 1))
		{
			return world::MakeBlock(types.lantern);
		}

		if (isShop)
		{
			// Striped cloth across the whole front
			if (in_v >= -3 && in_y == storeyHeight - 1 + in_v && Within(in_u, 1, in_plan.width - 2))
			{
				return world::MakeBlock((in_u - 1) / 2 % 2 == 0 ? in_plan.awning : types.awningCream, TurnTowards(in_plan, 0, 1));
			}

			// Goods set out on the pavement at the ends
			const bool atEnd = Within(in_u, 1, 3) || Within(in_u, in_plan.width - 4, 3);

			if (atEnd && atDoor == false && in_v >= -2 && in_u != in_plan.door - 2 && in_u != in_plan.door + doorWidth + 1)
			{
				const int stack = static_cast<int>(Hash(in_u, 4, in_v, in_plan.seed) % 3u);

				if (in_y < stack)
				{
					return world::MakeBlock(types.crate);
				}

				if (in_y == stack && Hash(in_u, 5, in_v, in_plan.seed) % 2u == 0)
				{
					return world::MakeBlock(types.flowers);
				}
			}

			return std::nullopt;
		}

		if (in_plan.porch)
		{
			if (const Placed porch = Porch(in_plan, in_u, in_y, in_v))
			{
				return porch;
			}
		}

		// A bed of flowers under the windows, with the odd bush, behind a low fence
		const bool clear = Within(in_u, in_plan.door - 3, doorWidth + 6) == false && Within(in_u, 0, in_plan.width);

		if (clear && in_v == -1 && in_y < 2)
		{
			const bool isBush = Hash(in_u / 3, 6, 0, in_plan.seed) % 4u == 0;

			if (isBush || in_y == 0)
			{
				return world::MakeBlock(isBush ? types.leaf : types.flowers);
			}
		}

		if (clear && in_v == -5 && in_y < 3)
		{
			return world::MakeBlock(types.fence, TurnTowards(in_plan, 0, 1));
		}

		return std::nullopt;
	}

	// Shutters either side of the windows on a house's front and upstairs on a shop's, and flowers beneath
	Placed DressWindow(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		const int storey = in_y / storeyHeight;
		const int row = in_y % storeyHeight;
		const int face = storey > 0 ? -in_plan.jetty : 0;

		if (in_y < 0 || storey >= in_plan.storeys || in_v != face - 1 || Within(in_u, 1, in_plan.width - 2) == false)
		{
			return std::nullopt;
		}

		if (in_plan.lot.kind == Kind::SHOP && storey == 0)
		{
			return std::nullopt;
		}

		const Wall wall = { .inwardU = 0, .inwardV = 1, .side = 0, .along = in_u, .length = in_plan.width };
		const Bay bay = BayAt(in_u, in_plan.width);

		if (HasWindow(in_plan, wall, bay, storey) == false)
		{
			return std::nullopt;
		}

		const int position = bay.position - (bay.size - 4 + 1) / 2;

		if ((position == -1 || position == 4) && Within(row, 4, 5))
		{
			return world::MakeBlock(in_plan.shutter, TurnTowards(in_plan, 0, 1));
		}

		// A window box, with a board to stand on
		if (Within(position, 0, 4) && storey > 0 && (row == 3 || row == 4) && Hash(bay.index, 7, storey, in_plan.seed) % 3u != 0)
		{
			return world::MakeBlock(row == 3 ? types.planks : types.flowers, TurnTowards(in_plan, 0, 1));
		}

		return std::nullopt;
	}

	Placed BuildingAt(const Plan& in_plan, int in_u, int in_y, int in_v)
	{
		if (const Placed chimney = Chimney(in_plan, in_u, in_y, in_v))
		{
			return chimney;
		}

		// The upper storey starts further forward when it leans out
		const int front = in_y >= storeyHeight ? -in_plan.jetty : 0;
		const bool inside = Within(in_u, 0, in_plan.width) && in_v >= front && in_v < in_plan.depth;

		if (inside && in_y < in_plan.WallTop())
		{
			const bool atSide = in_u == 0 || in_u == in_plan.width - 1;
			const bool atEnd = in_v == front || in_v == in_plan.depth - 1;

			if (in_y < 0)
			{
				// Laid level with the ground, so there is no step up at the door. A rug before the fire
				const bool isRug = in_plan.lot.kind == Kind::HOUSE && Within(in_u, 3, 9) && Within(in_v, in_plan.chimney - 6, 13);

				if (atSide || (atEnd && Within(in_u, in_plan.door, doorWidth) == false))
				{
					return world::MakeBlock(types.stone);
				}

				return isRug ? world::MakeBlock(types.rug) : world::MakeBlock(types.planks, TurnTowards(in_plan, 1, 0));
			}

			if (atEnd)
			{
				const bool isFront = in_v == front;

				return WallAt(in_plan, { .inwardU = 0, .inwardV = isFront ? 1 : -1, .side = isFront ? 0 : 1, .along = in_u, .length = in_plan.width }, in_y);
			}

			if (atSide)
			{
				const bool isLeft = in_u == 0;

				return WallAt(in_plan, { .inwardU = isLeft ? 1 : -1, .inwardV = 0, .side = isLeft ? 2 : 3, .along = in_v - front, .length = in_plan.depth - front }, in_y);
			}

			return InsideAt(in_plan, in_u, in_y, in_v);
		}

		if (const Placed roof = RoofAt(in_plan, in_u, in_y, in_v))
		{
			return roof;
		}

		if (const Placed window = DressWindow(in_plan, in_u, in_y, in_v))
		{
			return window;
		}

		if (in_v < 0)
		{
			return FrontAt(in_plan, in_u, in_y, in_v);
		}

		return std::nullopt;
	}

	// Two cobbled streets, one past the row of fronts and one turning off it, with gravel along their edges
	Placed StreetAt(int64_t in_x, int64_t in_z, uint64_t in_seed)
	{
		// How far inside a street a place is, negative outside
		const int64_t along = std::min({ in_z + 30, -16 - in_z, in_x + 78, 52 - in_x });
		const int64_t off = std::min({ in_x - 38, 52 - in_x, in_z + 30, 46 - in_z });
		const int64_t inside = std::max(along, off);
		const uint64_t hash = Hash(in_x, 8, in_z, in_seed);

		if (inside < static_cast<int64_t>(hash % 2u))
		{
			return std::nullopt;
		}

		return world::MakeBlock(inside < 1 + static_cast<int64_t>((hash >> 8) % 2u) ? types.gravel : types.path, static_cast<uint32_t>(hash >> 62));
	}
}

void village::Initialize()
{
	types.stone = world::FindBlockType("base:stone");
	types.brick = world::FindBlockType("base:brick");
	types.timber = world::FindBlockType("base:timber");
	types.planks = world::FindBlockType("base:planks");
	types.path = world::FindBlockType("base:path");
	types.gravel = world::FindBlockType("base:gravel");
	types.window = world::FindBlockType("base:window");
	types.flowers = world::FindBlockType("base:flowers");
	types.leaf = world::FindBlockType("base:leaf");
	types.crate = world::FindBlockType("base:crate");
	types.lantern = world::FindBlockType("base:lantern");
	types.shelf = world::FindBlockType("base:shelf");
	types.fence = world::FindBlockType("base:fence");
	types.rug = world::FindBlockType("base:rug");
	types.awningCream = world::FindBlockType("base:awning_cream");

	types.plasters = { world::FindBlockType("base:plaster"), world::FindBlockType("base:plaster_warm"), world::FindBlockType("base:plaster_cool") };
	types.awnings = { world::FindBlockType("base:awning_red"), world::FindBlockType("base:awning_green"), world::FindBlockType("base:awning_blue") };
	types.shutters = { world::FindBlockType("base:shutter_red"), world::FindBlockType("base:shutter_green"), world::FindBlockType("base:shutter_blue") };

	types.roofs = { {
		{ world::FindBlockType("base:tile_slope"), world::FindBlockType("base:tile_corner") },
		{ world::FindBlockType("base:slate_slope"), world::FindBlockType("base:slate_corner") },
		{ world::FindBlockType("base:thatch_slope"), world::FindBlockType("base:thatch_corner") },
	} };
}

void village::Place(const world::ChunkCoord& in_chunk, uint64_t in_seed, std::span<world::BlockEntry> inout_blocks)
{
	constexpr int64_t size = world::chunkBlocks;

	const int64_t minX = in_chunk.x * size;
	const int64_t minY = in_chunk.y * size;
	const int64_t minZ = in_chunk.z * size;

	// The ground the village stands on ends at 0, so its streets are the layer of blocks just below
	if (minY <= -1 && minY + size > -1)
	{
		for (int64_t z = 0; z < size; ++z)
		{
			for (int64_t x = 0; x < size; ++x)
			{
				if (const Placed street = StreetAt(minX + x, minZ + z, in_seed))
				{
					inout_blocks[static_cast<size_t>(world::ChunkBlockIndex(static_cast<int>(x), static_cast<int>(-1 - minY), static_cast<int>(z)))] = *street;
				}
			}
		}
	}

	for (int lot = 0; lot < static_cast<int>(lots.size()); ++lot)
	{
		const Plan plan = MakePlan(lot, in_seed);
		const bool isSouth = plan.lot.facing == Facing::SOUTH;

		// The building's bounds in the world. A south front has u along x and v along -z, and a west one
		// has u along z and v along x
		const int64_t startU = (isSouth ? plan.lot.x : plan.lot.z) - plan.width / 2;
		const int64_t lowU = startU - reachSide;
		const int64_t highU = startU + plan.width + reachSide;
		const int64_t lowV = -reachFront;
		const int64_t highV = plan.depth + reachSide;

		const int64_t lowX = isSouth ? lowU : plan.lot.x + lowV;
		const int64_t highX = isSouth ? highU : plan.lot.x + highV;
		const int64_t lowZ = isSouth ? plan.lot.z - highV + 1 : lowU;
		const int64_t highZ = isSouth ? plan.lot.z - lowV + 1 : highU;

		for (int64_t z = std::max(minZ, lowZ); z < std::min(minZ + size, highZ); ++z)
		{
			for (int64_t y = std::max<int64_t>(minY, -1); y < std::min<int64_t>(minY + size, plan.Top() + 1); ++y)
			{
				for (int64_t x = std::max(minX, lowX); x < std::min(minX + size, highX); ++x)
				{
					const int u = static_cast<int>((isSouth ? x : z) - startU);
					const int v = static_cast<int>(isSouth ? plan.lot.z - z : x - plan.lot.x);

					if (const Placed placed = BuildingAt(plan, u, static_cast<int>(y), v))
					{
						inout_blocks[static_cast<size_t>(world::ChunkBlockIndex(static_cast<int>(x - minX), static_cast<int>(y - minY), static_cast<int>(z - minZ)))] = *placed;
					}
				}
			}
		}
	}
}
