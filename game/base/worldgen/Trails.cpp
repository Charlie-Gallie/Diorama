#include "Trails.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <vector>

#include "Flats.hpp"
#include "Hash.hpp"
#include "Land.hpp"
#include "Noise.hpp"
#include "solar/world/World.hpp"

using namespace solar;

namespace
{
// In meters. Doubles, as trails go on however far out somebody walks.
struct Place
{
	double x = 0.0;
	double z = 0.0;
};

// Where trails meet or end around the garage.
enum Stop : size_t
{
	DRIVE,
	YARD,
	WEST_HOUSE,
	SOUTH_HOUSE,
	EAST_HOUSE,
	BARN,
	RUIN,
	TEST_HOUSE,
	STOP_COUNT,
};

constexpr std::array<Place, STOP_COUNT> STOPS = { {
	{ -1.0, 23.0 },
	{ 14.0, 1.0 },
	{ -35.0, 35.0 },
	{ 5.0, 55.0 },
	{ 37.0, 39.0 },
	{ 38.0, -25.0 },
	{ -39.0, -31.0 },
	{ 97.0, 33.0 },
} };

struct Link
{
	Stop from = DRIVE;
	Stop to = DRIVE;

	// Made by cars, with a strip of grass between two ruts.
	bool isTrack = false;
};

constexpr std::array<Link, 7> LINKS = { {
	{ DRIVE, SOUTH_HOUSE, true },
	{ DRIVE, WEST_HOUSE },
	{ DRIVE, EAST_HOUSE },
	{ YARD, BARN },
	{ WEST_HOUSE, RUIN },
	{ EAST_HOUSE, TEST_HOUSE },
	{ SOUTH_HOUSE, EAST_HOUSE },
} };

// Further out there is one place in every square of this many meters. The one around the origin has those above
// instead.
constexpr double CELL = 128.0;
constexpr double CELL_JITTER = 38.0;

// What nobody can walk through, from one corner to the other. The flats without a building yet are kept clear as well.
struct Obstacle
{
	double minX = 0.0;
	double minZ = 0.0;
	double maxX = 0.0;
	double maxZ = 0.0;
};

constexpr std::array<Obstacle, 3> OBSTACLES = { {
	// The garage, the stair to the caves and the test house.
	{ -7.0, -13.0, 10.0, -3.0 },
	{ -11.0, 3.0, -6.0, 20.0 },
	{ 86.0, 4.0, 109.0, 27.0 },
} };

// Seeds of the separate choices.
enum Choice : uint64_t
{
	PLACE_X = 700,
	PLACE_Z,
	EXISTS,
	WANDER,
	WOBBLE,
	FAINTNESS,
};

struct Trail
{
	bool isTrack = false;
	std::vector<Place> points;

	// Around all of the points.
	Place low;
	Place high;
};

// Every trail anybody has asked for. Dropped when there are too many, as they are quick to find again.
constexpr size_t MOST_KEPT = 256;
std::map<std::array<int64_t, 3>, Trail> found;
uint64_t foundSeed = 0;

// One piece of a trail that comes near the chunk being made, in meters from its corner.
struct Piece
{
	float fromX = 0.0f;
	float fromZ = 0.0f;
	float alongX = 0.0f;
	float alongZ = 0.0f;
	bool isTrack = false;
};

std::vector<Piece> pieces;
int64_t cornerX = 0;
int64_t cornerZ = 0;

// Nothing further from a trail than this can tell that it is there, in meters.
constexpr float REACH = 7.0f;

bool IsInTheWay(const Place& in_place)
{
	const bool isBuilt = std::any_of(OBSTACLES.begin(), OBSTACLES.end(), [&](const Obstacle& in_obstacle)
	{
		return in_place.x > in_obstacle.minX && in_place.x < in_obstacle.maxX && in_place.z > in_obstacle.minZ &&
			in_place.z < in_obstacle.maxZ;
	});

	return isBuilt || std::any_of(FLATS.begin(), FLATS.end(), [&](const Flat& in_flat)
	{
		const double away = std::max(std::abs(in_place.x - in_flat.x), std::abs(in_place.z - in_flat.z));
		return in_flat.isAtZero == false && away < in_flat.reach;
	});
}

// One place that a way could go through.
struct Node
{
	// Of the cheapest way there. Nobody has found one yet if it is this much.
	float cost = 1.0e9f;
	float height = 0.0f;

	// How far to the side that way was a step before.
	int from = 0;
};

// Finds a way between two places by going along the straight line in steps, a little to one side or the other at each,
// and keeping the cheapest way to every one of those.
std::vector<Place> FindWay(const Place& in_from, const Place& in_to, uint64_t in_seed)
{
	constexpr double STEP = 4.0;
	constexpr double ASIDE = 1.25;
	constexpr int SIDES = 10;
	constexpr int WAYS = 2 * SIDES + 1;

	// How much is paid for a meter of climbing, for turning aside, for rock, and for how much one place is liked less
	// than another for no reason at all, which is what makes it wander.
	constexpr float CLIMBING = 3.0f;
	constexpr float TURNING = 1.2f;
	constexpr float ROCK = 12.0f;
	constexpr float DISLIKE = 0.5f;

	const double length = std::hypot(in_to.x - in_from.x, in_to.z - in_from.z);
	const int stepCount = std::max(2, static_cast<int>(length / STEP));
	const Place along = { (in_to.x - in_from.x) / stepCount, (in_to.z - in_from.z) / stepCount };
	const Place aside = { -(in_to.z - in_from.z) / length * ASIDE, (in_to.x - in_from.x) / length * ASIDE };

	const auto placeAt = [&](int in_step, int in_side)
	{
		return Place{
			in_from.x + along.x * in_step + aside.x * in_side,
			in_from.z + along.z * in_step + aside.z * in_side,
		};
	};

	std::vector<std::array<Node, WAYS>> nodes(static_cast<size_t>(stepCount) + 1);

	for (int step = 0; step <= stepCount; ++step)
	{
		// Both ends are where they are.
		const int widest = std::min({ SIDES, step, stepCount - step });

		for (int side = -widest; side <= widest; ++side)
		{
			const Place place = placeAt(step, side);
			const auto x = static_cast<int64_t>(std::floor(place.x * BLOCKS_PER_METER));
			const auto z = static_cast<int64_t>(std::floor(place.z * BLOCKS_PER_METER));
			const Land land = GetLand(x, z, in_seed);

			Node& node = nodes[static_cast<size_t>(step)][static_cast<size_t>(side + SIDES)];
			node.height = land.height;

			if (step == 0)
			{
				node.cost = 0.0f;
				continue;
			}

			for (int before = std::max(side - 1, -SIDES); before <= std::min(side + 1, SIDES); ++before)
			{
				const Node& last = nodes[static_cast<size_t>(step) - 1][static_cast<size_t>(before + SIDES)];
				const float cost = last.cost + std::abs(land.height - last.height) * CLIMBING +
					static_cast<float>(std::abs(side - before)) * TURNING;

				if (cost < node.cost)
				{
					node.cost = cost;
					node.from = before;
				}
			}

			node.cost += land.outcrop * ROCK + Perlin({ x, z }, ToBlocks(40.0f), in_seed + WANDER) * DISLIKE;
			node.cost += IsInTheWay(place) ? 1000.0f : 0.0f;
		}
	}

	std::vector<Place> way;

	for (int step = stepCount, side = 0; step >= 0; --step)
	{
		way.push_back(placeAt(step, side));
		side = nodes[static_cast<size_t>(step)][static_cast<size_t>(side + SIDES)].from;
	}

	return way;
}

// Cuts the corners off a few times, which leaves none that can be seen.
void Smooth(std::vector<Place>& inout_points)
{
	for (int pass = 0; pass < 3; ++pass)
	{
		std::vector<Place> smooth = { inout_points.front() };

		for (size_t index = 0; index + 1 < inout_points.size(); ++index)
		{
			const Place& from = inout_points[index];
			const Place& to = inout_points[index + 1];
			smooth.push_back({ from.x * 0.75 + to.x * 0.25, from.z * 0.75 + to.z * 0.25 });
			smooth.push_back({ from.x * 0.25 + to.x * 0.75, from.z * 0.25 + to.z * 0.75 });
		}

		smooth.push_back(inout_points.back());
		inout_points = std::move(smooth);
	}
}

// Adds the pieces of a trail that come near the chunk, and finds the trail first if nobody has yet.
void AddTrail(
	const std::array<int64_t, 3>& in_key,
	const Place& in_from,
	const Place& in_to,
	bool in_isTrack,
	uint64_t in_seed
)
{
	constexpr double CHUNK = static_cast<double>(world::chunkBlocks) / BLOCKS_PER_METER;

	// The furthest to the side that a way is looked for.
	constexpr double STRAY = 14.0;

	const Place corner = {
		static_cast<double>(cornerX) / BLOCKS_PER_METER,
		static_cast<double>(cornerZ) / BLOCKS_PER_METER,
	};

	const auto isNear = [&](const Place& in_low, const Place& in_high, double in_margin)
	{
		return in_low.x - in_margin < corner.x + CHUNK && in_high.x + in_margin > corner.x &&
			in_low.z - in_margin < corner.z + CHUNK && in_high.z + in_margin > corner.z;
	};

	const auto lowest = [](const Place& in_a, const Place& in_b)
	{
		return Place{ std::min(in_a.x, in_b.x), std::min(in_a.z, in_b.z) };
	};
	const auto highest = [](const Place& in_a, const Place& in_b)
	{
		return Place{ std::max(in_a.x, in_b.x), std::max(in_a.z, in_b.z) };
	};

	if (isNear(lowest(in_from, in_to), highest(in_from, in_to), STRAY + REACH) == false)
	{
		return;
	}

	auto known = found.find(in_key);

	if (known == found.end())
	{
		Trail trail = {
			.isTrack = in_isTrack,
			.points = FindWay(in_from, in_to, in_seed),
			.low = in_from,
			.high = in_from,
		};
		Smooth(trail.points);

		for (const Place& point : trail.points)
		{
			trail.low = lowest(trail.low, point);
			trail.high = highest(trail.high, point);
		}

		known = found.emplace(in_key, std::move(trail)).first;
	}

	const Trail& trail = known->second;

	if (isNear(trail.low, trail.high, REACH) == false)
	{
		return;
	}

	for (size_t index = 0; index + 1 < trail.points.size(); ++index)
	{
		const Place& from = trail.points[index];
		const Place& to = trail.points[index + 1];

		if (isNear(lowest(from, to), highest(from, to), REACH))
		{
			pieces.push_back({
				.fromX = static_cast<float>(from.x - corner.x),
				.fromZ = static_cast<float>(from.z - corner.z),
				.alongX = static_cast<float>(to.x - from.x),
				.alongZ = static_cast<float>(to.z - from.z),
				.isTrack = trail.isTrack,
			});
		}
	}
}

double ToShare(uint64_t in_hash)
{
	return static_cast<double>(in_hash >> 40) / static_cast<double>(1 << 24);
}

// The place of a square of land, as seen from another one. Around the origin it is whichever stop is closest.
Place GetPlaceOf(int64_t in_cellX, int64_t in_cellZ, const Place& in_seenFrom, uint64_t in_seed)
{
	if (in_cellX == 0 && in_cellZ == 0)
	{
		return *std::min_element(STOPS.begin() + WEST_HOUSE, STOPS.end(), [&](const Place& in_a, const Place& in_b)
		{
			return std::hypot(in_a.x - in_seenFrom.x, in_a.z - in_seenFrom.z) <
				std::hypot(in_b.x - in_seenFrom.x, in_b.z - in_seenFrom.z);
		});
	}

	const double asideX = ToShare(Hash(in_cellX, 0, in_cellZ, in_seed + PLACE_X)) * 2.0 - 1.0;
	const double asideZ = ToShare(Hash(in_cellX, 0, in_cellZ, in_seed + PLACE_Z)) * 2.0 - 1.0;

	return {
		static_cast<double>(in_cellX) * CELL + asideX * CELL_JITTER,
		static_cast<double>(in_cellZ) * CELL + asideZ * CELL_JITTER,
	};
}

// The square to the east has the test house in it, which has a trail of its own.
bool IsTaken(int64_t in_cellX, int64_t in_cellZ)
{
	return in_cellX == 1 && in_cellZ == 0;
}

// Trails from a square to some of those after it, so that each pair is only looked at once.
void AddTrailsOf(int64_t in_cellX, int64_t in_cellZ, uint64_t in_seed)
{
	struct Way
	{
		int64_t x = 0;
		int64_t z = 0;
		double share = 0.0;
	};

	constexpr std::array<Way, 4> WAYS = { { { 1, 0, 0.75 }, { 0, 1, 0.75 }, { 1, 1, 0.25 }, { -1, 1, 0.25 } } };

	for (size_t index = 0; index < WAYS.size(); ++index)
	{
		const Way& way = WAYS[index];
		const int64_t toX = in_cellX + way.x;
		const int64_t toZ = in_cellZ + way.z;
		const auto number = static_cast<int64_t>(index);

		if (IsTaken(in_cellX, in_cellZ) || IsTaken(toX, toZ) ||
			ToShare(Hash(in_cellX, number, in_cellZ, in_seed + EXISTS)) > way.share)
		{
			continue;
		}

		const Place middle = { static_cast<double>(in_cellX) * CELL, static_cast<double>(in_cellZ) * CELL };
		const Place to = GetPlaceOf(toX, toZ, middle, in_seed);
		const Place from = GetPlaceOf(in_cellX, in_cellZ, to, in_seed);

		AddTrail({ in_cellX, in_cellZ, number }, from, to, false, in_seed);
	}
}

float GetAmount(float in_distance, bool in_isTrack, float in_faintness)
{
	const float path = SmoothStep(1.45f, 0.1f, in_distance);

	if (in_isTrack == false)
	{
		// Never more than a little, as feet alone do not wear a field down to the earth.
		constexpr float MOST = 0.38f;

		return std::min(path * in_faintness, MOST);
	}

	constexpr float HALF_APART = 0.9f;

	const float ruts = SmoothStep(0.7f, 0.0f, std::abs(in_distance - HALF_APART));
	const float between = SmoothStep(2.2f, 0.8f, in_distance) * 0.35f;

	return std::max(ruts, between) * in_faintness;
}
}

void trails::Forget()
{
	found.clear();
	pieces.clear();
}

void trails::Prepare(int64_t in_chunkX, int64_t in_chunkZ, uint64_t in_seed)
{
	if (foundSeed != in_seed || found.size() > MOST_KEPT)
	{
		found.clear();
		foundSeed = in_seed;
	}

	pieces.clear();
	cornerX = in_chunkX * world::chunkBlocks;
	cornerZ = in_chunkZ * world::chunkBlocks;

	for (size_t index = 0; index < LINKS.size(); ++index)
	{
		const Link& link = LINKS[index];

		// No square has a trail with such a number.
		const auto number = static_cast<int64_t>(index) + 100;
		AddTrail({ 0, 0, number }, STOPS[link.from], STOPS[link.to], link.isTrack, in_seed);
	}

	// The middle of a square is at a whole number of them.
	constexpr auto CELL_BLOCKS = static_cast<int64_t>(CELL) * BLOCKS_PER_METER;
	const int64_t cellX = FloorDivide(cornerX + CELL_BLOCKS / 2, CELL_BLOCKS);
	const int64_t cellZ = FloorDivide(cornerZ + CELL_BLOCKS / 2, CELL_BLOCKS);

	for (int64_t z = cellZ - 2; z <= cellZ + 1; ++z)
	{
		for (int64_t x = cellX - 2; x <= cellX + 2; ++x)
		{
			AddTrailsOf(x, z, in_seed);
		}
	}
}

trails::Wear trails::GetWear(int64_t in_x, int64_t in_z, uint64_t in_seed)
{
	Wear wear;

	if (pieces.empty())
	{
		return wear;
	}

	// From the middle of the block.
	const float x = (static_cast<float>(in_x - cornerX) + 0.5f) / BLOCKS_PER_METER;
	const float z = (static_cast<float>(in_z - cornerZ) + 0.5f) / BLOCKS_PER_METER;

	// Nearest of each sort, as a footpath and a track can meet.
	std::array<float, 2> nearest = { wear.distance, wear.distance };

	for (const Piece& piece : pieces)
	{
		const float toX = x - piece.fromX;
		const float toZ = z - piece.fromZ;
		const float squared = piece.alongX * piece.alongX + piece.alongZ * piece.alongZ;
		const float share =
			std::clamp((toX * piece.alongX + toZ * piece.alongZ) / std::max(squared, 1.0e-6f), 0.0f, 1.0f);
		const float distance = std::hypot(toX - piece.alongX * share, toZ - piece.alongZ * share);

		float& best = nearest[piece.isTrack ? 1 : 0];
		best = std::min(best, distance);
	}

	wear.distance = std::min(nearest[0], nearest[1]);

	if (wear.distance > REACH)
	{
		return wear;
	}

	// Its edges come and go, and in most places it has nearly grown over.
	const NoisePoint point = { in_x, in_z };
	const float wobble = Perlin(point, ToBlocks(2.5f), in_seed + WOBBLE) * 0.3f;
	const float faintness = std::clamp(0.25f + Perlin(point, ToBlocks(9.0f), in_seed + FAINTNESS) * 0.8f, 0.0f, 0.5f);

	for (size_t sort = 0; sort < nearest.size(); ++sort)
	{
		const float width = sort == 0 ? 1.5f : 2.4f;
		wear.dryness = std::max(wear.dryness, SmoothStep(width, width * 0.35f, nearest[sort] + wobble));

		const float distance = std::max(nearest[sort] + wobble * (sort == 0 ? 1.0f : 0.5f), 0.0f);
		wear.amount = std::max(wear.amount, GetAmount(distance, sort == 1, faintness));
	}

	return wear;
}
