#pragma once

#include "solar/core/Math.hpp"
#include "solar/render/CutawayView.hpp"
#include "world/RoomMap.hpp"

#include <cstdint>
#include <vector>

namespace solar::cutaway
{
	// Fades blocks away and back, from the top down and from the bottom up. It is told what should be gone and gets there from
	// wherever it is, so a block never changes by more than a little from one frame to the next, and one that is already how it
	// should be is never touched
	class BlockFader
	{
	public:
		// What should be gone from a column, and the building it is part of, which says when each block of it goes
		struct Column
		{
			uint64_t gone = 0;

			// 0 for none
			uint16_t building = 0;

			// Where the walls end and what is over the rooms begins, and one past the highest block. Everything over the
			// walls goes for as long as the building is open
			uint8_t lid = 0;
			uint8_t top = 0;

			// How far down a wall goes
			uint8_t low = 0;
		};

		// Everything is whole, at once
		void Reset();

		// The map has moved. Everything stays where it is in the world and goes on towards what it was going to
		void MoveTo(const glm::i64vec3& in_minBlock);

		// Every column of the map. in_isAtOnce skips the way there
		void SetTargets(const world::RoomMap& in_rooms, std::vector<Column> in_columns, bool in_isAtOnce);

		void Update(float in_deltaTime);

		// What was asked for last
		const std::vector<Column>& GetTargets() const { return targets; }

		// Null when everything is whole
		const BlockFades* GetFades() const { return hasFades ? &fades : nullptr; }

		// How far a world block has faded, from 0 to BlockFades::clear
		uint8_t GetFade(const glm::i64vec3& in_block) const;

		// How many blocks are on their way
		size_t GetMovingCount() const { return moving.size(); }

	private:
		struct Moving
		{
			int column = 0;
			int y = 0;
			bool isGoing = false;

			// Seconds until it starts, and how much of it has gone, from 0 to 1
			float wait = 0.0f;
			float amount = 0.0f;
		};

		void Settle(int in_column, int in_y);
		void SettleAll();

		// Makes the box of what has faded hold a column too
		void AddToBox(int in_column);

		uint8_t& ValueOf(int in_column, int in_y) { return fades.values[static_cast<size_t>(world::RoomMap::BlockIndex(in_column, in_y))]; }

		std::vector<Column> targets;
		std::vector<Moving> moving;

		// By column, which of its blocks are in that list
		std::vector<uint64_t> isMoving;

		BlockFades fades;
		bool hasFades = false;

		// Whether something has gone that rays are not sent straight through yet, and how long nothing has moved for
		bool isLoose = false;
		float restTime = 0.0f;
	};
}
