#pragma once

#include "net/Messages.hpp"
#include "solar/world/World.hpp"
#include "world/EntityStore.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace solar::world
{
	// The client's half of entities: keeps its own copy of the server's, under handles of its own.
	//
	// What the server says arrives unevenly, late or not at all, while the copy has to move evenly. So the copy is played
	// back a little behind the newest that has arrived, by as much as arrivals have lately been held up. On a perfect
	// connection that is not at all, and the copy is always exactly what the server has
	class EntityView
	{
	public:
		// Takes note of what the server says there is. It is played back by Step
		void Receive(const net::Entities& in_message);

		// Moves the copy on by one tick. Called once a tick, whether or not anything has arrived
		void Step(EntityStore& inout_entities);

		// The last tick there is news of, or zero if there has been none
		uint64_t GetNewestTick() const { return newestTick; }

		// The entity the player controls, as a handle into the copy
		Entity GetPlayer() const { return player; }

		// Converts an entity of the copy to the handle the server has for it.
		// Returns an invalid entity if it is not in the copy.
		Entity FindServerEntity(Entity in_entity) const;

		// How far behind the newest news the copy is, in ticks
		double GetTicksBehind() const { return newestTick > 0 ? static_cast<double>(newestTick) - playedTick : 0.0; }

	private:
		// What an entity was at the end of a tick, and until the next of these if that says it did not move in between
		struct Moment
		{
			uint64_t tick = 0;
			EntityState state;
		};

		struct Copy
		{
			// Not valid until playback has got to when it was spawned
			Entity entity;

			// From the last one played back on, so never empty
			std::vector<Moment> moments;

			// What the copy was last made to be
			EntityState shown;

			// The tick by which it had been destroyed, or zero
			uint64_t goneTick = 0;
		};

		struct PlayerMoment
		{
			uint64_t tick = 0;
			Entity entity;
			CharacterState character;
		};

		void ChooseTick();

		// False once it is gone
		bool Play(Copy& inout_copy, EntityStore& inout_entities) const;
		void PlayPlayer(EntityStore& inout_entities);

		// By the server's handle
		std::unordered_map<uint64_t, Copy> copies;
		std::vector<PlayerMoment> playerMoments;
		Entity player;

		// What each of the server's models is called, as the copy has numbers of its own
		std::unordered_map<ModelId, std::string> modelNames;

		uint64_t newestTick = 0;

		// How many times Step has been called, and the tick being played back, which can be between two
		int64_t steps = 0;
		double playedTick = 0.0;

		// How far the played tick is kept behind the count of steps
		double delay = 0.0;
		bool hasStarted = false;

		// The most the newest tick has been behind the count of steps, in the stretch of time being measured and the one before
		double longestWait = 0.0;
		double longestWaitBefore = 0.0;
		int stepsMeasured = 0;
	};
}
