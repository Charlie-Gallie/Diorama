#include "cutaway/BuildingCuts.hpp"

#include "solar/text/Format.hpp"
#include "world/ColumnValues.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace solar::cutaway
{
	namespace
	{
		using namespace world;

		constexpr int width = RoomMap::width;
		constexpr int height = RoomMap::height;
		constexpr size_t columnCount = RoomMap::columnCount;

		// The share of the floor of a room that a wall of it may hide, and how far behind it that may be at most, in blocks.
		// By the share alone, a wall of a large room could stay in front of it
		constexpr float mostHidden = 0.06f;
		constexpr float deepestHidden = 3.0f;

		// How much of that a wall that stands hides before it goes, how much one that has gone would have to hide to stay that
		// way, and what is between those for one that is seen for the first time
		constexpr float goesAt = 1.0f;
		constexpr float comesBackAt = 0.6f;
		constexpr float newGoesAt = 0.8f;

		// The same for another building, as a share of the floor
		constexpr float buildingGoesAt = 0.08f;
		constexpr float buildingComesBackAt = 0.04f;

		// Where on the player nothing may be in the way, in blocks from their feet
		constexpr std::array<double, 2> bodyHeights = { 3.8, 6.2 };

		// How far all round them has to be clear before a building that hid them comes back, in blocks. Far enough that somebody
		// who turns round is not back behind it a moment later
		constexpr int clearReach = 8;

		// How much room there has to be round the camera, in blocks, or whatever is there fills the view
		constexpr int cameraReach = 4;

		// How near a door has to be for whoever is there to be on their way in or out, and how far out from it they are then
		// taken to be. A doorway hides whoever is in it from nearly everywhere, and it would be no use to open the building for
		// that when they are in it a moment later
		constexpr double doorReach = 6.0;
		constexpr double doorReachUp = 4.0;
		constexpr double doorOut = 8.0;

		// How many seconds another building has to be in the way before it goes, so running past the corner of one does nothing,
		// and out of it before it comes back
		constexpr float goesAfter = 0.1f;
		constexpr float comesBackAfter = 0.8f;

		constexpr size_t mostBuildings = 64;

		// Further than anything in the map
		constexpr double farAway = 4.0 * width;

		const Door* FindDoor(const Building& in_building, const glm::dvec3& in_feet)
		{
			const Door* nearest = nullptr;
			double least = doorReach;

			for (const Door& door : in_building.doors)
			{
				const glm::dvec3 away = in_feet - door.middle;
				const double distance = std::sqrt(away.x * away.x + away.z * away.z);

				if (std::abs(away.y) <= doorReachUp && distance < least)
				{
					nearest = &door;
					least = distance;
				}
			}

			return nearest;
		}
	}

	void BuildingCuts::Reset()
	{
		BlockFader kept = std::move(fader);
		kept.Reset();

		*this = {};
		fader = std::move(kept);
	}

	void BuildingCuts::MoveTo(const glm::i64vec3& in_minBlock)
	{
		chosen.clear();
		chosenOf.clear();
		fader.MoveTo(in_minBlock);
	}

	void BuildingCuts::Choose(const std::vector<Building>& in_buildings, const Place& in_place)
	{
		const bool wasIn = place.building >= 0;

		chosen.clear();
		place = in_place;
		highest = 0;
		chosenOf.assign(columnCount, 0);
		parts.assign(columnCount, {});
		isKept.assign(columnCount, 0);
		isStale = true;

		const std::vector<BlockFader::Column>& targets = fader.GetTargets();

		for (size_t index = 0; index < in_buildings.size(); ++index)
		{
			const Building& building = in_buildings[index];
			const bool isOwn = static_cast<int>(index) == in_place.building;

			// The last place is kept for their own
			const bool isLookedAt = isOwn || (building.around == in_place.space && chosen.size() + 1 < mostBuildings);

			const Storey* storey = &building.storeys.front();

			for (const Storey& other : building.storeys)
			{
				storey = isOwn ? &building.storeys[static_cast<size_t>(in_place.storey)] : (other.floor <= in_place.floor + 2 ? &other : storey);
			}

			if (isLookedAt)
			{
				highest = std::max(highest, building.top);
				chosen.push_back({ .building = &building, .storey = storey, .isOwn = isOwn });
			}

			// How it is now is only known by what has gone from it, as it may have been called something else until now, and cut
			// at another storey. Whatever that was, its highest blocks went
			int overCount = 0;
			int overGone = 0;
			std::vector<IVec2> wallCounted(storey->wallLengths.size());

			for (int z = building.low.y; z < building.high.y; ++z)
			{
				for (int x = building.low.x; x < building.high.x; ++x)
				{
					const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(x, z));
					const Storey::Column& part = storey->columns[static_cast<size_t>(building.ColumnIndex(x, z))];

					if (part.open == Storey::uncut && part.group == 0 && part.room == 0)
					{
						continue;
					}

					if (isLookedAt == false)
					{
						isKept[column] = 1;
						continue;
					}

					chosenOf[column] = static_cast<uint16_t>(chosen.size());
					parts[column] = part;

					const uint64_t gone = targets[column].gone;

					overCount += part.open != Storey::uncut ? 1 : 0;
					overGone += part.open != Storey::uncut && HasBlock(gone, height - 1) ? 1 : 0;

					if (const std::vector<uint16_t>& walls = storey->groups[part.group]; walls.size() == 1)
					{
						wallCounted[walls.front()] += IVec2(1, HasBlock(gone, storey->lid - 1) ? 1 : 0);
					}
				}
			}

			if (isLookedAt)
			{
				Chosen& one = chosen.back();

				one.isCut = overGone * 2 > overCount;

				for (const IVec2& counted : wallCounted)
				{
					one.isWallDown.push_back(counted.y * 2 > counted.x ? 1 : 0);
				}
			}
		}

		hasLeft = in_place.isNew && in_place.building < 0 && wasIn;
	}

	template <typename Visitor>
	void BuildingCuts::Look(const RoomMap& in_rooms, const glm::dvec3& in_from, const glm::dvec3& in_way, Visitor&& in_visit) const
	{
		if (in_way.y <= 0.0)
		{
			return;
		}

		// As far as the top of the highest building
		const double furthest = std::min((static_cast<double>(highest) - in_from.y) / in_way.y, 1.0);

		const IVec2 step(in_way.x < 0.0 ? -1 : 1, in_way.z < 0.0 ? -1 : 1);
		const glm::dvec2 across(1.0 / std::max(std::abs(in_way.x), 1e-9), 1.0 / std::max(std::abs(in_way.z), 1e-9));

		IVec2 at(static_cast<int>(std::floor(in_from.x)), static_cast<int>(std::floor(in_from.z)));
		glm::dvec2 next(std::abs(at.x + (step.x > 0 ? 1 : 0) - in_from.x) * across.x, std::abs(at.y + (step.y > 0 ? 1 : 0) - in_from.z) * across.y);
		double along = 0.0;

		while (along < furthest && IsInMap(at))
		{
			const double leave = std::min(std::min(next.x, next.y), furthest);
			const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(at.x, at.y));

			if (chosenOf[column] != 0)
			{
				const size_t index = chosenOf[column] - 1u;
				const int low = std::max(static_cast<int>(std::floor(in_from.y + in_way.y * along)), chosen[index].storey->floor);
				const uint64_t met = in_rooms.solid[column] & BitsFrom(low, static_cast<int>(std::floor(in_from.y + in_way.y * leave)) + 1);

				if (met != 0)
				{
					in_visit(index, parts[column], LowestBit(met));
				}
			}

			along = leave;

			if (next.x <= next.y)
			{
				at.x += step.x;
				next.x += across.x;
			}
			else
			{
				at.y += step.y;
				next.y += across.y;
			}
		}
	}

	uint64_t BuildingCuts::FindHiding(const RoomMap& in_rooms, const glm::dvec3& in_feet, const glm::dvec3& in_way) const
	{
		uint64_t found = 0;

		for (const double up : bodyHeights)
		{
			Look(in_rooms, in_feet + glm::dvec3(0.0, up, 0.0), in_way, [&](size_t in_index, const Storey::Column& in_part, int)
			{
				// Something that only sticks out is not worth opening the whole of it for
				found |= in_part.isOutside ? 0 : uint64_t{ 1 } << in_index;
			});
		}

		return found;
	}

	uint64_t BuildingCuts::FindTouching(const RoomMap& in_rooms, const glm::dvec3& in_camera) const
	{
		const IVec3 at(glm::floor(in_camera));
		const uint64_t near = at.y + cameraReach < 0 || at.y - cameraReach >= height ? 0 : BitsFrom(std::max(at.y - cameraReach, 0), std::min(at.y + cameraReach + 1, height));
		uint64_t found = 0;

		for (int z = at.z - cameraReach; z <= at.z + cameraReach; ++z)
		{
			for (int x = at.x - cameraReach; x <= at.x + cameraReach; ++x)
			{
				if (IsInMap({ x, z }) == false)
				{
					continue;
				}

				const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(x, z));

				if (chosenOf[column] != 0 && (in_rooms.solid[column] & near) != 0)
				{
					found |= uint64_t{ 1 } << (chosenOf[column] - 1u);
				}
			}
		}

		return found;
	}

	void BuildingCuts::LookAtFloor(const RoomMap& in_rooms, const Sight& in_sight)
	{
		buildingCounts.assign(chosen.size(), 0);
		wallCounts.clear();

		for (const Chosen& one : chosen)
		{
			if (one.isOwn)
			{
				wallCounts.resize(one.storey->wallLengths.size());
			}
		}

		// The last look each of them was in the way of, as they only count once for each
		std::vector<int> buildingLooks(buildingCounts.size(), -1);
		std::vector<int> wallLooks(wallCounts.size(), -1);
		int look = 0;

		for (const glm::dvec3& point : in_sight.floor)
		{
			Look(in_rooms, point, in_sight.towardsCamera * farAway, [&](size_t in_index, const Storey::Column& in_part, int in_y)
			{
				const Chosen& one = chosen[in_index];

				if (buildingLooks[in_index] != look)
				{
					buildingLooks[in_index] = look;
					++buildingCounts[in_index];
				}

				if (one.isOwn == false || in_y >= one.storey->lid)
				{
					return;
				}

				// Nothing of a corner by itself, which stands for as long as the walls either side of it do
				const std::vector<uint16_t>& walls = one.storey->groups[in_part.group];

				if (walls.size() == 1 && wallLooks[walls.front()] != look)
				{
					wallLooks[walls.front()] = look;
					++wallCounts[walls.front()];
				}
			});

			++look;
		}
	}

	bool BuildingCuts::ChooseWalls()
	{
		bool hasChanged = false;

		for (Chosen& one : chosen)
		{
			if (one.isOwn == false)
			{
				continue;
			}

			for (size_t wall = 1; wall < wallCounts.size(); ++wall)
			{
				const float spared = static_cast<float>(lastFloor.size()) * mostHidden;
				const float most = std::min(spared, deepestHidden * static_cast<float>(one.storey->wallLengths[wall]) / blocksEach);
				const float hides = static_cast<float>(wallCounts[wall]) / std::max(most, 0.5f);

				const bool wasDown = one.isWallDown[wall] != 0;
				const bool isDown = hides >= (place.isNew ? newGoesAt : (wasDown ? comesBackAt : goesAt));

				one.isWallDown[wall] = isDown ? 1 : 0;
				hasChanged = hasChanged || isDown != wasDown;
			}
		}

		return hasChanged;
	}

	bool BuildingCuts::ChooseBuildings(const RoomMap& in_rooms, const Sight& in_sight, float in_deltaTime)
	{
		const glm::dvec3 way = in_sight.camera - in_sight.feet;
		uint64_t hiding = FindHiding(in_rooms, in_sight.feet, way);

		// Whatever the camera goes through has to go wherever the player is
		uint64_t touching = FindTouching(in_rooms, in_sight.camera);

		for (const glm::dvec3& pass : in_sight.passes)
		{
			hiding |= FindHiding(in_rooms, in_sight.feet, pass - in_sight.feet);
			touching |= FindTouching(in_rooms, pass);
		}

		// What hides anywhere around them, which only matters once something has gone
		uint64_t hidingAround = 0;

		if (std::any_of(chosen.begin(), chosen.end(), [](const Chosen& in_one)
		{
			return in_one.isCut && in_one.isOwn == false;
		}))
		{
			const auto roomAt = [&](const glm::dvec3& in_point)
			{
				return in_rooms.FindRoom(in_rooms.minBlock + glm::i64vec3(glm::floor(in_point + glm::dvec3(0.0, 0.5, 0.0))));
			};

			const int here = roomAt(in_sight.feet);
			hidingAround = hiding;

			for (int z = -1; z <= 1; ++z)
			{
				for (int x = -1; x <= 1; ++x)
				{
					const glm::dvec3 point = in_sight.feet + glm::dvec3(x, 0.0, z) * static_cast<double>(clearReach);

					// Not through a wall
					hidingAround |= roomAt(point) == here ? FindHiding(in_rooms, point, way) : 0;
				}
			}
		}

		bool hasChanged = false;

		for (size_t index = 0; index < chosen.size(); ++index)
		{
			Chosen& one = chosen[index];
			const uint64_t bit = uint64_t{ 1 } << index;
			bool isCut = true;

			// What happens as the player goes from one room to another all happens together
			bool isAtOnce = one.isOwn;

			if (one.isOwn == false)
			{
				const float share = in_sight.floor.empty() ? 0.0f : static_cast<float>(buildingCounts[index]) / static_cast<float>(in_sight.floor.size());

				const Door* const door = FindDoor(*one.building, in_sight.feet);
				const bool isHiding = (hiding & bit) != 0;
				bool isHidingOut = isHiding;

				if (door != nullptr)
				{
					const glm::dvec3 out(door->middle.x + door->out.x * doorOut, in_sight.feet.y, door->middle.z + door->out.y * doorOut);
					isHidingOut = (FindHiding(in_rooms, out, way) & bit) != 0;
				}

				if (hasLeft && door != nullptr)
				{
					isCut = share >= buildingGoesAt || isHidingOut;
					isAtOnce = true;
				}
				else if (one.isCut)
				{
					isCut = share >= buildingComesBackAt || (hidingAround & bit) != 0 || isHidingOut;
				}
				else
				{
					isCut = share >= buildingGoesAt || (isHiding && isHidingOut);
					isAtOnce = place.isNew;
				}

				// There is no time to lose, as the camera is already on its way
				isCut = isCut || (touching & bit) != 0;
				isAtOnce = isAtOnce || (touching & bit) != 0;
			}

			one.wrongFor = isCut != one.isCut ? one.wrongFor + in_deltaTime : 0.0f;

			if (isCut != one.isCut && (isAtOnce || one.wrongFor >= (isCut ? goesAfter : comesBackAfter)))
			{
				one.isCut = isCut;
				one.wrongFor = 0.0f;
				hasChanged = true;
			}
		}

		hasLeft = false;

		return hasChanged;
	}

	bool BuildingCuts::AreDown(const Chosen& in_one, const std::vector<uint16_t>& in_walls)
	{
		return in_one.isOwn == false || std::all_of(in_walls.begin(), in_walls.end(), [&](uint16_t in_wall)
		{
			return in_one.isWallDown[in_wall] != 0;
		});
	}

	void BuildingCuts::SetTargets(const RoomMap& in_rooms, int in_edge, bool in_isAtOnce)
	{
		const std::vector<BlockFader::Column>& last = fader.GetTargets();
		std::vector<BlockFader::Column> columns(columnCount);

		for (size_t column = 0; column < columnCount; ++column)
		{
			if (chosenOf[column] == 0)
			{
				columns[column] = isKept[column] != 0 ? last[column] : BlockFader::Column{};
				continue;
			}

			const Chosen& one = chosen[chosenOf[column] - 1u];
			const Storey& storey = *one.storey;
			const Storey::Column& part = parts[column];
			const int edge = storey.floor + in_edge;

			int cut = part.open == Storey::uncut ? height : std::min<int>(part.open, storey.lid);

			if (one.isCut == false)
			{
				cut = height;
			}
			else if (part.room != 0 && (one.isOwn == false || part.room != place.room))
			{
				// Nothing that is in a room is shown to anyone outside it
				cut = storey.floor;
			}
			else if (part.group != 0 && AreDown(one, storey.groups[part.group]))
			{
				cut = std::min(edge, cut);
			}

			BlockFader::Column& target = columns[column];
			target.gone = BitsFrom(std::max(cut, storey.floor), height);
			target.building = chosenOf[column];
			target.lid = static_cast<uint8_t>(storey.lid);
			target.top = static_cast<uint8_t>(one.building->top);
			target.low = static_cast<uint8_t>(std::min(edge, storey.lid));
		}

		// Whatever that leaves in the air
		for (size_t index = 0; index < chosen.size(); ++index)
		{
			const Chosen& one = chosen[index];

			for (const Storey::Hanging& hanging : one.storey->hangings)
			{
				if (one.isCut == false || AreDown(one, hanging.walls) == false)
				{
					continue;
				}

				for (const auto& [spot, blocks] : hanging.blocks)
				{
					const int across = one.building->high.x - one.building->low.x;
					const size_t column = static_cast<size_t>(RoomMap::ColumnIndex(one.building->low.x + spot % across, one.building->low.y + spot / across));

					columns[column].gone |= chosenOf[column] == index + 1 ? blocks : 0;
				}
			}
		}

		fader.SetTargets(in_rooms, std::move(columns), in_isAtOnce);
	}

	std::string BuildingCuts::Describe() const
	{
		std::string walls = "-";
		int cut = 0;

		for (const Chosen& one : chosen)
		{
			cut += one.isCut && one.isOwn == false ? 1 : 0;

			for (size_t wall = 1; one.isOwn && wall < one.isWallDown.size(); ++wall)
			{
				walls += one.isWallDown[wall] != 0 ? '1' : '0';
			}
		}

		return text::Format("walls {} others {} moving {}", walls, cut, fader.GetMovingCount());
	}

	void BuildingCuts::Update(const RoomMap& in_rooms, const Sight& in_sight, int in_edge, bool in_isAtOnce, float in_deltaTime)
	{
		if (chosenOf.empty() == false)
		{
			bool hasChanged = isStale || in_edge != lastEdge;

			if (isStale || in_sight.towardsCamera != lastTowards || in_sight.floor != lastFloor)
			{
				lastTowards = in_sight.towardsCamera;
				lastFloor = in_sight.floor;
				blocksEach = in_sight.blocksEach;

				LookAtFloor(in_rooms, in_sight);
				hasChanged = ChooseWalls() || hasChanged;
			}

			hasChanged = ChooseBuildings(in_rooms, in_sight, in_deltaTime) || hasChanged;

			if (hasChanged || in_isAtOnce)
			{
				SetTargets(in_rooms, in_edge, in_isAtOnce);
			}

			lastEdge = in_edge;
			isStale = false;
			place.isNew = false;
		}

		fader.Update(in_deltaTime);
	}
}
