#pragma once

#include "cutaway/BlockFader.hpp"
#include "cutaway/Buildings.hpp"
#include "solar/core/Math.hpp"
#include "solar/render/CutawayView.hpp"
#include "world/RoomMap.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace solar::cutaway
{
	// What should be on screen, in blocks from the corner of the map
	struct Sight
	{
		// The floor of the room the player is in, and how many blocks of it each of these stands for. Empty when they are not in
		// one that can be seen as a whole
		std::vector<glm::dvec3> floor;
		float blocksEach = 1.0f;

		// The way to the camera from the middle of the view. The floor is looked at along it wherever the camera is, so that
		// only turning changes what hides it
		glm::dvec3 towardsCamera = { 0.0, 1.0, 0.0 };

		// Where the player last stood, and the camera itself
		glm::dvec3 feet = { 0.0, 0.0, 0.0 };
		glm::dvec3 camera = { 0.0, 0.0, 0.0 };

		// Where else the camera is about to be. A building that would be in the way there goes before it gets there
		std::vector<glm::dvec3> passes;
	};

	// Decides how much of every building is drawn.
	//
	// The one the player is in is open: everything over the storey they are on has gone, and each stretch of wall on it
	// stands or not by itself, going by how much of the room is behind it. Any other is whole, unless it is in the way of the
	// player or the room, when all that is left of it is the lowest blocks of its walls. Nothing goes by halves, so a building or
	// a wall only ever changes once for each thing that happens
	class BuildingCuts
	{
	public:
		// Which part of which building the player is in, and what else is looked at
		struct Place
		{
			// Negative when they are in none
			int building = -1;
			int storey = -1;
			int room = 0;

			// How high up they are, and the space the buildings around them stand in, which is 0 in the open. The rest of the
			// buildings stay as they are
			int floor = 0;
			int space = 0;

			// Whether this is somewhere else than last time, or only what the same place is called now
			bool isNew = true;
		};

		void Reset();
		void MoveTo(const glm::i64vec3& in_minBlock);

		// The buildings have to outlive this, or the next MoveTo
		void Choose(const std::vector<Building>& in_buildings, const Place& in_place);

		// in_edge is how much is left of a wall that is in the way, in blocks. in_isAtOnce skips the way there
		void Update(const world::RoomMap& in_rooms, const Sight& in_sight, int in_edge, bool in_isAtOnce, float in_deltaTime);

		const BlockFader& GetFader() const { return fader; }

		// What is cut and which walls are down, in a few words for recordings
		std::string Describe() const;

	private:
		struct Chosen
		{
			const Building* building = nullptr;
			const Storey* storey = nullptr;
			bool isOwn = false;

			// Whether it is open, or cut down to its lowest blocks if it is not the one the player is in
			bool isCut = false;

			// How many seconds it has been like that when it should be the other way
			float wrongFor = 0.0f;

			// By stretch of wall, for the one the player is in
			std::vector<uint8_t> isWallDown;
		};

		// Calls in_visit with the index of every building between two points, the column it meets the line in and the lowest
		// block it does so at
		template <typename Visitor>
		void Look(const world::RoomMap& in_rooms, const glm::dvec3& in_from, const glm::dvec3& in_way, Visitor&& in_visit) const;

		// Which buildings hide the player if they stand somewhere, as a bit for each
		uint64_t FindHiding(const world::RoomMap& in_rooms, const glm::dvec3& in_feet, const glm::dvec3& in_way) const;

		// Which buildings the camera would be in, or right up against, from somewhere
		uint64_t FindTouching(const world::RoomMap& in_rooms, const glm::dvec3& in_camera) const;

		void LookAtFloor(const world::RoomMap& in_rooms, const Sight& in_sight);
		bool ChooseWalls();
		bool ChooseBuildings(const world::RoomMap& in_rooms, const Sight& in_sight, float in_deltaTime);
		void SetTargets(const world::RoomMap& in_rooms, int in_edge, bool in_isAtOnce);

		// All that is not in the player's building are, once it is cut
		static bool AreDown(const Chosen& in_one, const std::vector<uint16_t>& in_walls);

		BlockFader fader;

		std::vector<Chosen> chosen;
		Place place;

		// By column of the map: which of those it belongs to, from 1, and what it is there. Empty until the next choice once the
		// map has moved
		std::vector<uint16_t> chosenOf;
		std::vector<Storey::Column> parts;

		// Columns of buildings that are not looked at
		std::vector<uint8_t> isKept;

		// One past the highest block of any of them
		int highest = 0;

		// Whether the player was in a building until now
		bool hasLeft = false;

		// How many of the looks at the floor each building and each wall of the player's own is in the way of
		std::vector<int> buildingCounts;
		std::vector<int> wallCounts;

		// What all of that was found from, to see whether any of it has to be found again
		bool isStale = true;
		std::vector<glm::dvec3> lastFloor;
		float blocksEach = 1.0f;
		glm::dvec3 lastTowards = { 0.0, 0.0, 0.0 };
		int lastEdge = 0;
	};
}
