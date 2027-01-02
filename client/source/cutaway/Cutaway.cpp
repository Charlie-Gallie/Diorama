#include "cutaway/Cutaway.hpp"

#include "Cutaway.hlsli"
#include "render/CutawayData.hpp"
#include "solar/text/Format.hpp"
#include "world/ColumnValues.hpp"
#include "world/Terrain.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <utility>

namespace solar
{
namespace
{
using world::RoomMap;

constexpr double blockMetres = static_cast<double>(world::blockVoxels) / world::voxelsPerMetre;

// Seconds for one view of a room to dissolve into the next
constexpr float changeTime = 0.15f;

// How many places on the floor of a room are looked at, spread over all of it
constexpr size_t mostLooks = 500;

// A room with stairs in it is on the storey those go down from until the player is this far down them, and again once they
// are this near the top on the way up, in blocks
constexpr int leavesAt = 5;
constexpr int comesBackAt = 3;

// Faster than anyone moves by themselves, other than by falling, in metres a second, and the least that counts as that
constexpr double fastestMove = 20.0;
constexpr double shortestLeap = 1.0;

// Raised a little, so standing exactly on a block is not taken for standing in it
DVec3 LiftFeet(const DVec3& in_feet)
{
	return { in_feet.x, in_feet.y + 0.1, in_feet.z };
}

glm::i64vec3 BlockOf(const DVec3& in_position)
{
	return glm::i64vec3(glm::floor(glm::dvec3(in_position.x, in_position.y, in_position.z) / blockMetres));
}

template <typename Result>
bool IsDone(const std::future<Result>& in_work)
{
	return in_work.valid() && in_work.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

int ToBlocks(float in_metres, int in_least, int in_most)
{
	return std::clamp(static_cast<int>(std::lround(in_metres / blockMetres)), in_least, in_most);
}
}

void Cutaway::Reset()
{
	if (hasRooms == false && finding.valid() == false)
	{
		return;
	}

	if (finding.valid())
	{
		finding.get();
	}

	if (looking.valid())
	{
		looking.get();
	}

	finder.Reset();
	cuts.Reset();
	view = {};
	hasStood = false;
	hasRooms = false;
	hasAnchor = false;
	hasShown = false;
	isAlone = false;
	room = 0;
	where = {};
	shownWhere = {};
}

void Cutaway::Update(const world::Terrain& in_terrain, const DVec3& in_feet, bool in_isOnGround, const Look& in_look, const Settings& in_settings, float in_deltaTime)
{
	UpdateStanding(in_feet, in_isOnGround, in_deltaTime);

	view.progress = std::min(view.progress + in_deltaTime / changeTime, 1.0f);
	view.outline = in_settings.outline;

	// Only two can be on screen at once, so the next waits for the last one to be all there. Nothing is ever half shown and
	// then gone
	const bool isNew = IsDone(looking) && view.progress >= 1.0f;

	if (isNew)
	{
		Show(looking.get());
	}

	// Looking reads the rooms, so they can only change between two looks. Nor do they in the frame that something new is
	// shown, as what follows from that has yet to be worked out
	if (IsDone(finding) && looking.valid() == false && isNew == false)
	{
		finding.get();

		// The one just used is written over next time
		std::swap(rooms, finder.map);
		std::swap(buildings, foundBuildings);
		finder.map.minBlock = rooms.minBlock;
		hasRooms = true;
		isPlaceStale = true;
		cuts.MoveTo(rooms.minBlock);

		// It goes by other names now
		shownWhere.room = shownWhere.room != 0 ? rooms.FindRoom(shownWhere.anchor) : 0;
		shownWhere.over = FindOver(shownWhere.room);
	}

	// The blocks are copied here, because the terrain may change under another thread
	if (finding.valid() == false && finder.Prepare(in_terrain, BlockOf(LiftFeet(in_feet))))
	{
		finding = std::async(std::launch::async, [this]
		{
			finder.Run();
			foundBuildings = cutaway::FindBuildings(finder.map);
		});
	}

	if (hasRooms == false)
	{
		return;
	}

	// What is being looked at goes by the names as they are now, and nothing else has to be known until it is done
	if (looking.valid() == false)
	{
		UpdateRoom();
		where = FindWhere();

		const int newEdge = ToBlocks(in_settings.edgeHeight, 1, RoomMap::height / 2);
		const int newAhead = ToBlocks(in_settings.seeAhead, 0, RoomMap::width / 2);

		isPlaceStale = isPlaceStale || IsSame(where, shownWhere) == false || newEdge != edge || newAhead != ahead;
		edge = newEdge;
		ahead = newAhead;

		if (isPlaceStale)
		{
			isPlaceStale = false;

			looking = std::async(std::launch::async, [this, in_where = where, in_edge = edge, in_ahead = ahead]
			{
				return FindPlace(in_where, in_edge, in_ahead);
			});
		}

		// Where the camera and the player are counts for the place that is shown, so it waits until that is where they are
		if (looking.valid() == false || isNew)
		{
			UpdateSight(in_look);
		}
	}

	cuts.Update(rooms, sight, edge, isAtOnce, in_deltaTime);
	isAtOnce = false;

	view.maps = { &maps[0], &maps[1] };
	view.fades = cuts.GetFader().GetFades();
}

// Whatever goes by where the player is takes them to be on the ground they last stood on, or lower once they have fallen past
// it. That way a jump makes no difference to any of it, and a fall does from its first moment
void Cutaway::UpdateStanding(const DVec3& in_feet, bool in_isOnGround, float in_deltaTime)
{
	const DVec3 moved = in_feet - feet;
	const double furthest = std::max(fastestMove * in_deltaTime, shortestLeap);

	// Somebody who was put somewhere else has nothing to do with the ground where they were
	const bool isNew = hasStood == false || std::max(std::hypot(moved.x, moved.z), moved.y) > furthest;

	standing = { in_feet.x, in_isOnGround || isNew ? in_feet.y : std::min(standing.y, in_feet.y), in_feet.z };
	feet = in_feet;
	hasStood = true;
}

// The room changes once the player is all the way into another, so standing in a doorway does not make it go back and forth
void Cutaway::UpdateRoom()
{
	const auto change = [&](const glm::i64vec3& in_block, int in_room)
	{
		anchor = in_block;
		hasAnchor = in_room != 0;
		room = in_room;
	};

	if (hasAnchor)
	{
		// Names are only good for the map they came with
		const int named = rooms.FindRoom(anchor);

		if (named == 0)
		{
			hasAnchor = false;
		}
		else
		{
			room = named;
		}
	}

	const DVec3 lifted = LiftFeet(standing);
	const glm::i64vec3 block = BlockOf(lifted);
	const int here = rooms.FindRoom(block);

	if (hasAnchor == false)
	{
		change(block, here);
		return;
	}

	if (here == room)
	{
		anchor = block;
		return;
	}

	constexpr double halfWidth = 0.2;

	for (const double x : { -halfWidth, halfWidth })
	{
		for (const double z : { -halfWidth, halfWidth })
		{
			if (rooms.FindRoom(BlockOf({ lifted.x + x, lifted.y, lifted.z + z })) == room)
			{
				return;
			}
		}
	}

	if (here != 0)
	{
		change(block, here);
	}
}

// Steps down into the ground are part of whatever they go down from
int Cutaway::FindOver(int in_room) const
{
	return rooms.rooms[static_cast<size_t>(in_room)].isSunken ? cutaway::FindSpaceOver(rooms, in_room) : in_room;
}

Cutaway::Where Cutaway::FindWhere() const
{
	Where found;
	found.stand = static_cast<int64_t>(std::floor(standing.y / blockMetres));

	if (room == 0 || rooms.rooms[static_cast<size_t>(room)].IsHidden() == false)
	{
		return found;
	}

	found.room = room;
	found.anchor = anchor;
	found.over = FindOver(room);

	const double level = standing.y / blockMetres - static_cast<double>(rooms.minBlock.y);
	int lowest = RoomMap::height;

	for (size_t index = 0; index < buildings.size(); ++index)
	{
		for (size_t number = 0; number < buildings[index].storeys.size(); ++number)
		{
			const cutaway::Storey& storey = buildings[index].storeys[number];

			if (found.over == 0 || std::find(storey.rooms.begin(), storey.rooms.end(), found.over) == storey.rooms.end())
			{
				continue;
			}

			const bool wasHere = shownWhere.building >= 0 && shownWhere.level == storey.floor + rooms.minBlock.y;

			if (storey.floor <= level + (wasHere ? leavesAt : comesBackAt))
			{
				found.building = static_cast<int>(index);
				found.storey = static_cast<int>(number);
				found.level = storey.floor + rooms.minBlock.y;
			}

			lowest = std::min(lowest, storey.floor);
		}
	}

	// Under all of those that it goes up to
	if (found.building < 0 && lowest < RoomMap::height)
	{
		found.level = lowest + rooms.minBlock.y;
		found.isUnder = true;
	}

	return found;
}

// On a storey, the steps down from a room are the same place as the room
bool Cutaway::IsSame(const Where& in_a, const Where& in_b)
{
	const bool isInA = in_a.building >= 0;
	const bool isInB = in_b.building >= 0;

	return in_a.over == in_b.over && isInA == isInB && in_a.isUnder == in_b.isUnder && in_a.level == in_b.level && (isInA || in_a.room == in_b.room);
}

Cutaway::Place Cutaway::FindPlace(const Where& in_where, int in_edge, int in_ahead) const
{
	Place found;
	found.where = in_where;
	found.cuts.building = in_where.building;
	found.cuts.storey = in_where.storey;
	found.cuts.room = in_where.over;
	found.cuts.floor = static_cast<int>(in_where.stand - rooms.minBlock.y);

	cutaway::RoomPlace look;
	look.edge = in_edge;
	look.ahead = in_ahead;

	const RoomMap::Room& here = rooms.rooms[static_cast<size_t>(in_where.room)];
	cutaway::RoomShape shape;

	if (in_where.room == 0)
	{
		shape = cutaway::FindRoomShape(rooms, {});
		found.map = cutaway::MakeRoomMap(rooms, shape, look);
		return found;
	}

	if (in_where.building >= 0)
	{
		look.building = &buildings[static_cast<size_t>(in_where.building)];
		look.storey = &look.building->storeys[static_cast<size_t>(in_where.storey)];
		look.around = look.building->around;
		look.columns = rooms.rooms[static_cast<size_t>(in_where.over)].columns;

		for (size_t index = 1; index < rooms.rooms.size(); ++index)
		{
			const RoomMap::Room& other = rooms.rooms[index];

			if (other.isSunken && cutaway::FindSpaceOver(rooms, static_cast<int>(index)) == in_where.over)
			{
				look.below.insert(look.below.end(), other.columns.begin(), other.columns.end());
			}
		}

		found.cuts.space = look.around;
	}
	else
	{
		// Only what is under the storey they are on their way down from
		const int top = in_where.isUnder ? static_cast<int>(in_where.level - rooms.minBlock.y) : RoomMap::height;

		for (const auto& [column, blocks] : here.columns)
		{
			if (const uint64_t under = blocks & world::BitsFrom(0, top); under != 0)
			{
				look.columns.emplace_back(column, under);
				look.whole.emplace_back(column, blocks);
			}
		}

		// Steps down from the open or from a cave have that around them, and steps down from a building do not
		look.isSunken = here.isSunken && in_where.isUnder == false;
		look.isAlone = look.isSunken == false;
		look.around = look.isSunken ? in_where.over : 0;
		found.cuts.space = look.isAlone ? in_where.room : look.around;
	}

	shape = cutaway::FindRoomShape(rooms, look.columns);

	if (look.isAlone == false)
	{
		// The same share of every part of it, whatever its shape
		const size_t step = look.columns.size() / mostLooks + 1;
		const int lowest = look.storey != nullptr ? look.storey->floor : 0;

		found.blocksEach = static_cast<float>(step);

		for (size_t index = 0; index < look.columns.size(); index += step)
		{
			const int column = look.columns[index].first;
			const IVec2 at = world::PlaceOf(column);

			found.floor.emplace_back(at.x + 0.5, static_cast<double>(std::max(shape.floors[static_cast<size_t>(column)], lowest)), at.y + 0.5);
		}
	}

	found.isAlone = look.isAlone;
	found.map = cutaway::MakeRoomMap(rooms, shape, look);

	return found;
}

void Cutaway::Show(Place&& in_place)
{
	// Nothing here was on screen until now, so there is nothing for it to change from.
	const bool isFirst = IsAroundPlayer() == false;

	// The room in the ground is all there is of it, so whatever happens to the buildings over it happens out of sight
	isAtOnce = isFirst || isAlone || in_place.isAlone;
	isAlone = in_place.isAlone;

	in_place.cuts.isNew = hasShown == false || IsSame(in_place.where, shownWhere) == false;
	shownWhere = in_place.where;
	cuts.Choose(buildings, in_place.cuts);

	sight.floor = std::move(in_place.floor);
	sight.blocksEach = in_place.blocksEach;

	view.current = 1 - view.current;
	view.progress = isFirst ? 1.0f : 0.0f;
	hasShown = true;

	CutawayMap& map = maps[static_cast<size_t>(view.current)];
	map = std::move(in_place.map);
	map.revision = ++lastRevision;
}

void Cutaway::UpdateSight(const Look& in_look)
{
	const auto toMap = [&](double in_x, double in_y, double in_z)
	{
		return glm::dvec3(in_x, in_y, in_z) / blockMetres - glm::dvec3(rooms.minBlock);
	};

	sight.camera = toMap(in_look.camera.x, in_look.camera.y, in_look.camera.z);
	sight.passes.clear();

	for (const DVec3& pass : in_look.passes)
	{
		sight.passes.push_back(toMap(pass.x, pass.y, pass.z));
	}

	sight.towardsCamera = -glm::dvec3(in_look.forward.x, in_look.forward.y, in_look.forward.z);
	sight.feet = toMap(standing.x, standing.y, standing.z);
}

bool Cutaway::IsAroundPlayer() const
{
	if (hasShown == false)
	{
		return false;
	}

	const glm::i64vec3 place = BlockOf(feet) - maps[static_cast<size_t>(view.current)].minBlock;

	// However high up they are, as a jump or a fall can take them out of the top or the bottom of it.
	return RoomMap::IsInside({ place.x, 0, place.z });
}

bool Cutaway::IsDrawn(const DVec3& in_position, bool in_isNow) const
{
	if (hasShown == false)
	{
		return true;
	}

	const glm::i64vec3 block = BlockOf(LiftFeet(in_position));

	return cutaway::IsInDrawnSpace(maps[static_cast<size_t>(in_isNow ? view.current : 1 - view.current)], block);
}

std::string Cutaway::Describe() const
{
	if (hasShown == false)
	{
		return "nothing";
	}

	const char* const kind = isAlone ? "ground" : (shownWhere.building >= 0 ? "storey" : (shownWhere.room != 0 ? "sunken" : "open"));

	return text::Format("{} level {} changed {:.2f} {}", kind, shownWhere.level, view.progress, cuts.Describe());
}

uint8_t Cutaway::GetFade(const DVec3& in_position) const
{
	return cuts.GetFader().GetFade(BlockOf(LiftFeet(in_position)));
}

bool Cutaway::IsWithPlayer(const DVec3& in_position) const
{
	return hasRooms == false || rooms.FindRoom(BlockOf(LiftFeet(in_position))) == room;
}

bool Cutaway::Raycast(const world::Terrain& in_terrain, const DVec3& in_origin, const DVec3& in_direction, double in_maxDistance, world::BlockHit& out_hit) const
{
	const auto isGone = [&](int64_t in_x, int64_t in_y, int64_t in_z)
	{
		return cuts.GetFader().GetFade({ in_x, in_y, in_z }) > BlockFades::gone / 2;
	};

	const CutawayMap& map = maps[static_cast<size_t>(view.current)];

	if (view.maps[0] == nullptr || map.layers == 0)
	{
		return world::RaycastBlocks(in_terrain, in_origin, in_direction, in_maxDistance, out_hit, isGone);
	}

	const glm::dvec3 origin(in_origin.x, in_origin.y, in_origin.z);
	const glm::dvec3 direction = glm::normalize(glm::dvec3(in_direction.x, in_direction.y, in_direction.z));

	const shader::CutawayRay ray = shader::CutRay(
		{ map.columns.data() },
		MakeCutawayConstants(map, map.minBlock, 0),
		Vec3(origin / blockMetres - glm::dvec3(map.minBlock)),
		Vec3(direction / blockMetres)
	);

	const auto look = [&](double in_from, double in_to)
	{
		// Just inside, so it is in no doubt which block that is
		const double from = in_from > 0.0 ? in_from + 0.0005 : 0.0;
		const glm::dvec3 start = origin + direction * from;

		if (in_to <= from || world::RaycastBlocks(in_terrain, { start.x, start.y, start.z }, in_direction, in_to - from, out_hit, isGone) == false)
		{
			return false;
		}

		// One it starts in was come into by whichever side is the furthest along the ray
		if (out_hit.distance <= 0.0)
		{
			double latest = -std::numeric_limits<double>::max();
			int side = 1;

			for (int axis = 0; axis < 3; ++axis)
			{
				const double face = static_cast<double>(out_hit.block[axis] + (direction[axis] > 0.0 ? 0 : 1)) * blockMetres;
				const double reached = direction[axis] != 0.0 ? (face - origin[axis]) / direction[axis] : -std::numeric_limits<double>::max();

				if (reached > latest)
				{
					latest = reached;
					side = axis;
				}

				out_hit.normal[axis] = 0;
			}

			out_hit.normal[side] = direction[side] > 0.0 ? -1 : 1;
		}

		out_hit.distance += from;
		return true;
	};

	const double gapStart = std::min<double>(ray.gapStart, in_maxDistance);

	return look(ray.start, gapStart) || (ray.gapEnd < in_maxDistance && look(std::max(ray.gapEnd, ray.start), in_maxDistance));
}
}
