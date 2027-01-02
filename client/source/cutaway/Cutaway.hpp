#pragma once

#include "cutaway/BuildingCuts.hpp"
#include "cutaway/Buildings.hpp"
#include "cutaway/RoomView.hpp"
#include "solar/core/DVec3.hpp"
#include "solar/render/CutawayView.hpp"
#include "world/CharacterMotor.hpp"
#include "world/RoomMap.hpp"

#include <array>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace solar
{
namespace world
{
class Terrain;
}

// Decides what is cut away so the player and the room they are in can be seen.
//
// Which rooms and buildings there are is worked out from the blocks alone on another thread, and only when those change
// or the player has gone some way. Then the player is in one place at a time, and everything follows from which that is:
//
//   in the open       every building is whole, or only the lowest of its walls if it hides them
//   in a building     the storey they are on is open, with the walls in front of the room they are in down
//   in the ground     the room and nothing else, as there is nothing there that could be taken away
//
// The first two take blocks away for real, which BuildingCuts decides, and what is left is drawn like anything else. For the
// last, rays from the camera start where they come into the room. Whatever is in a room the player is not in stays dark
class Cutaway
{
public:
	struct Settings
	{
		// How much is left of a wall in front of the room, and how far past the ways out of a room in the ground is shown, in
		// metres
		float edgeHeight = 0.25f;
		float seeAhead = 5.0f;

		// How strong the line round the room is, from 0 to 1
		float outline = 0.0f;
	};

	Cutaway() = default;

	// The work on other threads holds on to this object
	Cutaway(const Cutaway&) = delete;
	Cutaway& operator=(const Cutaway&) = delete;

	// The camera as it will be once it is done with any turn it is in the middle of, so nothing changes on the way there that
	// changes back
	struct Look
	{
		DVec3 camera;
		DVec3 forward;

		// Where else it goes on the way there, and soon after
		std::vector<DVec3> passes;
	};

	// in_feet is the centre of the base of the player
	void Update(const world::Terrain& in_terrain, const DVec3& in_feet, bool in_isOnGround, const Look& in_look, const Settings& in_settings, float in_deltaTime);

	// Shows the world as it is, at once
	void Reset();

	const CutawayView& GetView() const
	{
		return view;
	}

	// Whether anything is shown yet, and whether that is for where the player is now.
	// It is not for a moment after they were put somewhere else.
	bool HasShown() const
	{
		return hasShown;
	}

	bool IsAroundPlayer() const;

	// Whether rooms are being worked out right now.
	bool IsWorking() const
	{
		return finding.valid() || looking.valid();
	}

	// Whether something standing here is drawn, with what is shown now or with what that is changing from
	bool IsDrawn(const DVec3& in_position, bool in_isNow) const;

	// How far the blocks there have faded, from 0 to BlockFades::clear, which whatever stands on or among them does with them
	uint8_t GetFade(const DVec3& in_position) const;

	// Whether it is in the same room as the player
	bool IsWithPlayer(const DVec3& in_position) const;

	// The first block along a ray from the camera that is on screen
	bool Raycast(const world::Terrain& in_terrain, const DVec3& in_origin, const DVec3& in_direction, double in_maxDistance, world::BlockHit& out_hit) const;

	// Where it takes the player to be and what it is doing about that, in a few words for recordings
	std::string Describe() const;

private:
	// Which of the places a player can be in it is
	struct Where
	{
		// The room they are in, and somewhere in it, in world blocks. It is 0 in the open, however the rooms there are named
		int room = 0;
		glm::i64vec3 anchor = { 0, 0, 0 };

		// The same, or what the room goes down from if it is steps down
		int over = 0;

		// The block they stood on last
		int64_t stand = 0;

		// The building and the storey of it that they are on, or negative
		int building = -1;
		int storey = -1;

		// How high up the floor of that storey is, in world blocks, or that of the lowest the room goes up to when they are
		// under all of those
		int64_t level = 0;
		bool isUnder = false;
	};

	// Everything that follows from that
	struct Place
	{
		Where where;
		cutaway::BuildingCuts::Place cuts;

		// Nothing but the room is drawn
		bool isAlone = false;

		// The floor of the room, or nothing where that is not to be seen as a whole
		std::vector<glm::dvec3> floor;
		float blocksEach = 1.0f;

		CutawayMap map;
	};

	void UpdateStanding(const DVec3& in_feet, bool in_isOnGround, float in_deltaTime);
	void UpdateRoom();
	Where FindWhere() const;
	int FindOver(int in_room) const;
	static bool IsSame(const Where& in_a, const Where& in_b);
	Place FindPlace(const Where& in_where, int in_edge, int in_ahead) const;
	void Show(Place&& in_place);
	void UpdateSight(const Look& in_look);

	// Only change while nothing is looking at them
	world::RoomMap rooms;
	std::vector<cutaway::Building> buildings;
	bool hasRooms = false;

	// Where the player last stood in the room they are in, in world blocks, and which room that is
	glm::i64vec3 anchor = { 0, 0, 0 };
	bool hasAnchor = false;
	int room = 0;

	// Where they are, and the same but as high up as they last stood
	DVec3 feet;
	DVec3 standing;
	bool hasStood = false;

	// Where the player is, and where they were for what is shown
	Where where;
	Where shownWhere;
	bool isPlaceStale = false;
	bool isAlone = false;
	int edge = 1;
	int ahead = 0;

	cutaway::BuildingCuts cuts;
	cutaway::Sight sight;

	// Whether the buildings are to be how they should be from the next frame on
	bool isAtOnce = false;

	std::array<CutawayMap, 2> maps;
	bool hasShown = false;
	uint64_t lastRevision = 0;
	CutawayView view;

	// Both take too long for a frame. What the finder is working on is its own, and the look only reads the rooms. These
	// come last, as they wait for that to be done before anything it uses goes
	world::RoomFinder finder;
	std::vector<cutaway::Building> foundBuildings;
	std::future<void> finding;
	std::future<Place> looking;
};
}
